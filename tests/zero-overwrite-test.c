/* Overwrite zeroes the old object, then copies.
 * A C++ 1.4.0 success is matched byte for byte.
 * A C++ 1.4.0 throw returns -1 with every byte unchanged.
 * A C++ 1.4.0 fault keeps the bytes of the walk that ignores overlap.
 * An inline composite is sized from its tag word.
 * A clear stops at the end of the segment.
 */
#define _GNU_SOURCE
#include "capnp_c.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include "overlap-layouts.h"

#if defined(__has_feature)
# if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#  define ZERO_ASAN 1
# endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
# define ZERO_ASAN 1
#endif
#ifndef ZERO_ASAN
# define ZERO_ASAN 0
#endif

static int fails;
static void bad(const char *s) { fprintf(stderr, "fail %s\n", s); fails++; }

/* Armed only around one capn_setp.
 * The first two allocations are the copy stacks.
 * malloc_bytes is their combined size.
 * The clear allocates nothing further.
 * ASan replaces malloc, and TSan calls malloc while its runtime starts.
 * Those builds leave the hook out.
 * Valgrind interposes too, so the count stays unused there.
 */
#if !ZERO_ASAN
static int under_vg(void)
{
	const char *p = getenv("LD_PRELOAD");

	return p && strstr(p, "vgpreload");
}
#endif
#if !ZERO_ASAN
static void *(*real_malloc)(size_t);
static int malloc_arm, malloc_fail, malloc_calls, malloc_limit = 2;
static size_t malloc_bytes;
void *malloc(size_t n)
{
	void *p;

	if (!real_malloc)
		real_malloc = dlsym(RTLD_NEXT, "malloc");
	if (malloc_arm) {
		malloc_calls++;
		if (malloc_fail && malloc_calls > malloc_limit)
			return NULL;
		p = real_malloc(n);
		if (p)
			malloc_bytes += n;
		return p;
	}
	return real_malloc(n);
}
#endif
static capn_ptr nul(void) { capn_ptr z; memset(&z, 0, sizeof z); return z; }
static void put_word(char *p, uint64_t v) {
	uint64_t x = capn_flip64(v); memcpy(p, &x, 8);
}
static uint64_t get_word(const char *p);
static int isa(const char *p, int n, unsigned char v) {
	int i; for (i = 0; i < n; i++) if ((unsigned char)p[i] != v) return 0;
	return 1;
}
static void chk(const char *n, const char *p, int len, unsigned char v) {
	if (!isa(p, len, v)) bad(n);
}
static uint64_t sp(int off, int dw, int ptrs) {
	return (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) dw << 32) | ((uint64_t) ptrs << 48);
}
static uint64_t lp(int off, int es, int count) {
	return 1ull | (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) es << 32) | ((uint64_t) count << 35);
}
static uint64_t fp(int id, int off, int dbl) {
	return (dbl ? 6ull : 2ull) | (uint64_t)off | ((uint64_t)id << 32);
}

/* A -1 from capn_setp must leave every segment byte as it was.
 * Construction into an empty slot is not snapshotted.
 */
static int (*lib_setp)(capn_ptr, int, capn_ptr) = capn_setp;

static int slot_occupied(capn_ptr p, int off)
{
	char *w = NULL;
	uint64_t v;

	if (!p.seg || !p.data || off < 0)
		return 0;
	if (p.type == CAPN_STRUCT) {
		if ((unsigned) off >= p.ptrs)
			return 0;
		w = p.data + p.datasz + (size_t) off * 8u;
	} else if (p.type == CAPN_PTR_LIST) {
		if (off >= p.len)
			return 0;
		w = p.data + (size_t) off * 8u;
	} else if (p.type == CAPN_LIST && p.ptrs) {
		size_t step = (size_t) p.datasz + 8u * (size_t) p.ptrs;

		if (off >= p.len)
			return 0;
		w = p.data + (size_t) off * step + (size_t) p.datasz;
	} else
		return 1;
	if (w < p.seg->data || w + 8 > p.seg->data + p.seg->len)
		return 1;
	memcpy(&v, w, 8);
	return v != 0;
}

static int watch_setp(capn_ptr p, int off, capn_ptr tgt)
{
	struct capn *c;
	struct capn_segment *sg;
	char *snap = NULL;
	size_t slen = 0, n = 0;
	int rc, armed = 0, clearing;

#if !ZERO_ASAN
	armed = malloc_arm;
#endif
	clearing = tgt.type == CAPN_NULL && !tgt.data && !tgt.seg;
	c = p.seg ? p.seg->capn : NULL;
	if (!armed && c && (clearing || slot_occupied(p, off))) {
		for (sg = c->seglist; sg; sg = sg->next)
			slen += sg->len;
		snap = (char *) malloc(slen ? slen : 1);
		if (snap) {
			n = 0;
			for (sg = c->seglist; sg; sg = sg->next) {
				if (sg->len && sg->data)
					memcpy(snap + n, sg->data, sg->len);
				n += sg->len;
			}
		}
	}
	rc = lib_setp(p, off, tgt);
	if (rc == -1 && snap && c) {
		n = 0;
		for (sg = c->seglist; sg; sg = sg->next) {
			if (n + sg->len > slen ||
			    (sg->len && sg->data &&
			     memcmp(snap + n, sg->data, sg->len)))
				bad("dirty-fail");
			n += sg->len;
		}
		if (n != slen)
			bad("dirty-fail");
	}
	free(snap);
	return rc;
}
#define capn_setp(p, off, tgt) watch_setp(p, off, tgt)

static void struct_row(void) {
	struct capn c; capn_ptr r, s;
	capn_init_malloc(&c); r = capn_root(&c);
	s = capn_new_struct(r.seg, 8, 0); memset(s.data, 0xa5, 8);
	capn_setp(r, 0, s); capn_setp(r, 0, nul());
	chk("struct", s.data, 8, 0); capn_free(&c);
}
static void data_row(void) {
	struct capn c; capn_ptr r; capn_list8 L;
	capn_init_malloc(&c); r = capn_root(&c);
	L = capn_new_list8(r.seg, 8); memset(L.p.data, 0xa5, 8);
	capn_setp(r, 0, L.p); capn_setp(r, 0, nul());
	chk("data", L.p.data, 8, 0); capn_free(&c);
}
static void ptrlist_row(void) {
	struct capn c; capn_ptr r, pl, s;
	capn_init_malloc(&c); r = capn_root(&c);
	pl = capn_new_ptr_list(r.seg, 1);
	s = capn_new_struct(r.seg, 8, 0); memset(s.data, 0xa5, 8);
	capn_setp(pl, 0, s); capn_setp(r, 0, pl); capn_setp(r, 0, nul());
	chk("ptrlist", s.data, 8, 0); capn_free(&c);
}
static void composite_row(void) {
	struct capn c; capn_ptr r, L;
	capn_init_malloc(&c); r = capn_root(&c);
	L = capn_new_struct_list(r.seg, 1, 8, 0); memset(L.data, 0xa5, 8);
	capn_setp(r, 0, L); capn_setp(r, 0, nul());
	chk("composite", L.data, 8, 0);
	chk("composite-tag", L.data - 8, 8, 0); capn_free(&c);
}
static void self_row(void) {
	struct capn c; capn_ptr r, s, live; int n;
	capn_init_malloc(&c); r = capn_root(&c);
	s = capn_new_struct(r.seg, 8, 0); memset(s.data, 0xa5, 8);
	capn_setp(r, 0, s); n = s.seg->len; live = capn_getp(r, 0, 1);
	if (capn_setp(r, 0, live) || !capn_getp(r, 0, 1).data ||
	    capn_getp(r, 0, 1).data[0] || s.data[0] || s.seg->len <= n)
		bad("self");
	capn_free(&c);
}
static void shared_row(void) {
	struct capn c; capn_ptr r, box, olds, news, child, copy;
	capn_init_malloc(&c); r = capn_root(&c);
	box = capn_new_struct(r.seg, 0, 2);
	olds = capn_new_struct(r.seg, 0, 1);
	news = capn_new_struct(r.seg, 0, 1);
	child = capn_new_struct(r.seg, 8, 0); memset(child.data, 0xa5, 8);
	capn_setp(olds, 0, child); capn_setp(news, 0, child);
	capn_setp(box, 0, olds); capn_setp(box, 1, news);
	if (capn_setp(box, 0, news)) bad("shared set");
	copy = capn_getp(capn_getp(box, 0, 1), 0, 1);
	if (!copy.data || copy.data[0] || child.data[0]) bad("shared");
	capn_free(&c);
}
static void twice_row(void) {
	struct capn c; capn_ptr r, n1, n2, leaf, dest, dummy, copy; int n;
	capn_init_malloc(&c); r = capn_root(&c);
	n1 = capn_new_struct(r.seg, 0, 1); n2 = capn_new_struct(r.seg, 0, 1);
	leaf = capn_new_struct(r.seg, 8, 0); memset(leaf.data, 0xa5, 8);
	capn_setp(n1, 0, leaf); capn_setp(n2, 0, leaf);
	dest = capn_new_struct(r.seg, 0, 1);
	dummy = capn_new_struct(r.seg, 8, 0); memset(dummy.data, 0x11, 8);
	capn_setp(dest, 0, dummy); n = dest.seg->len;
	capn_setp(dest, 0, n1); capn_setp(dest, 0, n2);
	copy = capn_getp(capn_getp(dest, 0, 1), 0, 1);
	if ((unsigned char)leaf.data[0] != 0xa5 || !copy.data ||
	    (unsigned char)copy.data[0] != 0xa5 || copy.data == leaf.data ||
	    dest.seg->len <= n)
		bad("twice");
	capn_free(&c);
}
static void cap_row(void) {
	struct capn c; capn_ptr r, box, inner, iface;
	uint64_t w;
	int rc;
	capn_init_malloc(&c); r = capn_root(&c);
	box = capn_new_struct(r.seg, 0, 1);
	inner = capn_new_struct(r.seg, 0, 1);
	iface = capn_new_interface(r.seg, 0, 0); iface.cap_idx = 4;
	capn_setp(inner, 0, iface); capn_setp(box, 0, inner);
	rc = capn_setp(box, 0, nul());
	memcpy(&w, inner.data, 8);
	w = capn_flip64(w);
	if (rc != -1 || w != (3ull | (4ull << 32)))
		bad("cap");
	capn_free(&c);
}

static struct capn_segment *prep(struct capn *c, int n, int nest) {
	capn_ptr r;
	capn_init_malloc(c);
	if (nest) c->nesting_limit = nest;
	r = capn_root(c);
	if (!r.seg || r.seg->cap < n) return NULL;
	memset(r.seg->data, 0, (size_t)n);
	if (r.seg->len < n) r.seg->len = n;
	return r.seg;
}
static void wire(const char *name, void (*fill)(char *), int n, int nest,
		 int elem, int zoff, int zn, int koff) {
	struct capn c; struct capn_segment *s; capn_ptr el;
	s = prep(&c, n, nest);
	if (!s) { bad(name); return; }
	fill(s->data);
	if (elem) {
		el = capn_getp(capn_getp(capn_root(&c), 0, 1), 0, 1);
		if (capn_setp(el, 0, nul())) bad(name);
	} else if (capn_setp(capn_root(&c), 0, nul())) bad(name);
	chk(name, s->data + zoff, zn, 0);
	if (koff >= 0) chk(name, s->data + koff, 8, 0x5a);
	if (elem && s->data[8] != 4) bad(name);
	capn_free(&c);
}
static void far_fill(char *p) {
	put_word(p, fp(0, 8, 0)); put_word(p + 8, sp(0, 1, 0));
	memset(p + 16, 0xa5, 8); memset(p + 24, 0x5a, 8);
}
static void dbl_fill(char *p) {
	put_word(p, fp(0, 8, 1)); put_word(p + 8, fp(0, 24, 0)); put_word(p + 16, sp(0, 1, 0));
	memset(p + 24, 0xa5, 8); memset(p + 32, 0x5a, 8);
}
static void pad_fill(char *p) {
	put_word(p, fp(0, 8, 0)); put_word(p + 8, fp(0, 16, 1));
	put_word(p + 16, fp(0, 32, 0)); put_word(p + 24, sp(0, 1, 0));
	memset(p + 32, 0xa5, 8); memset(p + 40, 0x5a, 8);
}
static void deep_fill(char *p) {
	int i;
	for (i = 0; i < 63; i++) put_word(p + 8 * i, sp(0, 0, 1));
	put_word(p + 63 * 8, fp(0, 64 * 8, 0));
	put_word(p + 64 * 8, fp(0, 65 * 8, 1));
	put_word(p + 65 * 8, fp(0, 67 * 8, 0));
	put_word(p + 66 * 8, sp(0, 1, 0));
	memset(p + 67 * 8, 0xa5, 8); memset(p + 68 * 8, 0x5a, 8);
}
static void rej_fill(char *p) {
	put_word(p, lp(0, 7, 1)); put_word(p + 8, (2ull << 2) | (1ull << 32));
	memset(p + 16, 0xa5, 8); memset(p + 24, 0x5a, 8);
}
static void null_fill(char *p) {
	put_word(p, lp(0, 7, 1)); put_word(p + 8, (1ull << 2) | (1ull << 48));
	put_word(p + 16, fp(0, 24, 0)); put_word(p + 24, sp(0, 1, 0));
	memset(p + 32, 0xa5, 8); memset(p + 40, 0x5a, 8);
}
static void reject_row(void) {
	struct capn c; struct capn_segment *s; capn_ptr g;
	s = prep(&c, 32, 0); rej_fill(s->data);
	g = capn_getp(capn_root(&c), 0, 1);
	if (g.type != CAPN_NULL) bad("reject read");
	capn_setp(capn_root(&c), 0, nul());
		/* Tag says two data words.
	 * Both words are cleared with the tag.
	 */
	chk("reject-body", s->data, 32, 0);
	capn_free(&c);
}

static void chain_row(int n, const char *name) {
	struct capn c; capn_ptr r, s, leaf; int i;
	capn_init_malloc(&c); r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 1);
	capn_setp(r, 0, s);
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_struct(r.seg, 0, 1);
		capn_setp(s, 0, nxt);
		s = nxt;
	}
	leaf = capn_new_struct(r.seg, 8, 0);
	memset(leaf.data, 0xa5, 8);
	capn_setp(s, 0, leaf);
	if (capn_setp(r, 0, nul()) || !leaf.data || leaf.data[0]) bad(name);
	capn_free(&c);
}
static void limit_row(void) {
	struct capn c; capn_ptr r, box, sib, sec, s; size_t used;
	capn_init_malloc(&c);
	c.traversal_limit = 8;
	r = capn_root(&c);
	box = capn_new_struct(r.seg, 0, 2);
	sib = capn_new_struct(r.seg, 8, 0); memset(sib.data, 0x11, 8);
	sec = capn_new_struct(r.seg, 8, 0); memset(sec.data, 0xa5, 8);
	capn_setp(box, 0, sib); capn_setp(box, 1, sec); capn_setp(r, 0, box);
	(void) capn_getp(box, 0, 1);
	used = c.traversal_used;
	if (capn_setp(box, 1, nul()) || !sec.data || sec.data[0] ||
	    c.traversal_used != used)
		bad("limit");
	capn_free(&c);
	capn_init_malloc(&c);
	c.traversal_limit = 8;
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 8, 0); memset(s.data, 0xa5, 8);
	capn_setp(r, 0, s);
	if (capn_setp(r, 0, nul()) || !s.data || s.data[0] || c.traversal_used)
		bad("rootlimit");
	capn_free(&c);
}
static void el_row(void) {
	struct capn c; capn_ptr r, list, el, old, other, neu, got;
	capn_init_malloc(&c); r = capn_root(&c);
	list = capn_new_struct_list(r.seg, 1, 0, 1);
	el = capn_getp(list, 0, 0);
	old = capn_new_struct(r.seg, 8, 0); memset(old.data, 0xa5, 8);
	capn_setp(el, 0, old);
	other = capn_new_struct(r.seg, 0, 1);
	neu = capn_new_struct(r.seg, 8, 0); memset(neu.data, 0xb6, 8);
	capn_setp(other, 0, neu);
	if (capn_setp(list, 0, other)) bad("el set");
	got = capn_getp(capn_getp(list, 0, 0), 0, 1);
	if (!old.data || old.data[0] || !neu.data ||
	    (unsigned char) neu.data[0] != 0xb6 || !got.data ||
	    (unsigned char) got.data[0] != 0xb6 || got.data == neu.data)
		bad("el");
	capn_free(&c);
	/* The same element is not zeroed. copyContentFrom returns first. */
	capn_init_malloc(&c); r = capn_root(&c);
	list = capn_new_struct_list(r.seg, 1, 0, 1);
	el = capn_getp(list, 0, 0);
	old = capn_new_struct(r.seg, 8, 0); memset(old.data, 0xa5, 8);
	capn_setp(el, 0, old);
	if (capn_setp(list, 0, el) || !old.data ||
	    (unsigned char) old.data[0] != 0xa5)
		bad("elself");
	capn_free(&c);
}

/* A shorter source stops at its own pointers. The word after it stays. */
static void short_row(int data, int ptrs, int ptrnext, const char *name) {
	struct capn c; capn_ptr r, list, el, src, child, sec, old0, old1, p0, p1;
	char *next; int rc, off;
	capn_init_malloc(&c); r = capn_root(&c);
	list = capn_new_struct_list(r.seg, 1, 0, 2);
	el = capn_getp(list, 0, 0);
	old0 = capn_new_struct(r.seg, 8, 0); memset(old0.data, 0xa5, 8);
	old1 = capn_new_struct(r.seg, 8, 0); memset(old1.data, 0xc3, 8);
	capn_setp(el, 0, old0); capn_setp(el, 1, old1);
	child = nul();
	sec = nul();
	if (ptrs) {
		child = capn_new_struct(r.seg, 8, 0); memset(child.data, 0xb6, 8);
	}
	if (ptrnext) {
		sec = capn_new_struct(r.seg, 8, 0); memset(sec.data, 0x5a, 8);
	}
	src = capn_new_struct(r.seg, data, ptrs);
	if (data) memset(src.data, 0x11, data);
	if (ptrs) capn_setp(src, 0, child);
	next = src.data + data + 8 * ptrs;
	if (next != r.seg->data + r.seg->len) bad(name);
	if (ptrnext) {
		off = (int) ((sec.data - (next + 8)) / 8);
		put_word(next, ((uint64_t) ((uint32_t) off & 0x3fffffffu) << 2) | (1ull << 32));
	} else {
		memset(next, 0xa5, 8);
	}
	r.seg->len += 8;
	c.decode_err = 0;
	rc = capn_setp(list, 0, src);
	el = capn_getp(list, 0, 0);
	p0 = capn_getp(el, 0, 1);
	p1 = capn_getp(el, 1, 1);
	if (rc || c.decode_err || p1.type) bad(name);
	if ((unsigned char) old0.data[0] || (unsigned char) old1.data[0]) bad(name);
	if (ptrs) {
		if (!p0.data || (unsigned char) p0.data[0] != 0xb6 ||
		    p0.data == child.data || (unsigned char) child.data[0] != 0xb6)
			bad(name);
	} else if (p0.type) {
		bad(name);
	}
	if (ptrnext && (unsigned char) sec.data[0] != 0x5a) bad(name);
	if (!ptrnext && (unsigned char) next[0] != 0xa5) bad(name);
	capn_free(&c);
}
static void excess_row(int data, int sp, const char *name) {
	struct capn c; capn_ptr r, list, el, src, child; char *slot, *tag; int off;
	capn_init_malloc(&c); r = capn_root(&c);
	list = capn_new_struct_list(r.seg, 1, data, 2); el = capn_getp(list, 0, 0);
	child = capn_new_struct(r.seg, 8, 0); memset(child.data, 0xb6, 8);
	src = capn_new_struct(r.seg, 0, sp); capn_setp(src, 0, child);
	tag = capn_new_struct(r.seg, 24, 0).data;
	put_word(tag, (2ull << 2) | (1ull << 32)); memset(tag + 8, 0xc3, 8);
	slot = el.data + data + 8; off = (int) ((tag - slot - 8) / 8); put_word(slot, lp(off, 7, 1));
	if (capn_setp(list, 0, src) || capn_flip64(*(uint64_t *)(capn_getp(list, 0, 0).data + data + 8))) bad(name);
	capn_free(&c);
}
static void member_row(void) {
	struct capn c; capn_ptr r, slot, list, el, got;
	capn_init_malloc(&c); r = capn_root(&c);
	c.nesting_limit = 4;
	slot = capn_new_struct(r.seg, 0, 1);
	list = capn_new_struct_list(r.seg, 1, 8, 0);
	memset(list.data, 0xa5, 8);
	el = capn_getp(list, 0, 0);
	if (capn_setp(slot, 0, el)) bad("member");
	got = capn_getp(slot, 0, 1);
	if (!got.data || got.data == el.data || (unsigned char)got.data[0] != 0xa5)
		bad("member");
	capn_free(&c);
}
static void nullalloc_row(void) {
	struct capn c; capn_ptr r, s; int n;
	capn_init_malloc(&c); r = capn_root(&c);
	s = capn_new_struct(r.seg, 8, 0); memset(s.data, 0xa5, 8);
	capn_setp(r, 0, s); n = r.seg->len;
	if (capn_setp(r, 0, nul()) || capn_getp(r, 0, 1).type || s.data[0] ||
	    r.seg->len != n)
		bad("nullow");
	capn_free(&c);
}

static void attach(struct capn *c, struct capn_segment *s, char *b, size_t n)
{
	memset(s, 0, sizeof *s);
	s->data = b;
	s->len = n;
	s->cap = n;
	capn_append_segment(c, s);
}

static void no_a5(const char *name, struct capn *c)
{
	struct capn_segment *s;
	size_t i;

	for (s = c->seglist; s; s = s->next) {
		for (i = 0; i < s->len; i++) {
			if ((unsigned char) s->data[i] == 0xa5) {
				bad(name);
				return;
			}
		}
	}
}

static void spine_row(int n, int slot, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_struct(s.seg, 0, 2);
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);

		if (!nxt.data || !leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		if (slot == 0) {
			capn_setp(s, 0, leaf);
			capn_setp(s, 1, nxt);
		} else {
			capn_setp(s, 0, nxt);
			capn_setp(s, 1, leaf);
		}
		s = nxt;
	}
	{
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);

		if (!leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		capn_setp(s, slot, leaf);
	}
	if (capn_setp(r, 0, nul()))
		bad(name);
	no_a5(name, &c);
	capn_free(&c);
}

static void plist_row(int n, const char *name)
{
	struct capn c;
	capn_ptr r, top;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	top = capn_new_ptr_list(r.seg, 2);
	if (!top.data || capn_setp(r, 0, top)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_ptr_list(top.seg, 2);
		capn_ptr leaf = capn_new_struct(top.seg, 8, 0);

		if (!nxt.data || !leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		capn_setp(top, 0, nxt);
		capn_setp(top, 1, leaf);
		top = nxt;
	}
	{
		capn_ptr leaf = capn_new_struct(top.seg, 8, 0);

		if (!leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		capn_setp(top, 0, leaf);
	}
	if (capn_setp(r, 0, nul()))
		bad(name);
	no_a5(name, &c);
	capn_free(&c);
}

static void hash_row(int depth)
{
	struct capn c;
	capn_ptr r, s;
	struct capn_segment *sg;
	uint64_t h = 14695981039346656037ull;
	int i;
	char name[16];
	const uint64_t want64 = 0x3db112a315b3f42dull;
	const uint64_t want1000 = 0x9dfc7195db3c810full;

	sprintf(name, "h%d", depth);
	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 64, 1);
	capn_setp(r, 0, s);
	for (i = 1; i < depth; i++) {
		capn_ptr n = capn_new_struct(r.seg, 64, 1);

		capn_setp(s, 0, n);
		s = n;
	}
	{
		capn_ptr lf = capn_new_struct(r.seg, 8, 0);

		memset(lf.data, 0xa5, 8);
		capn_setp(s, 0, lf);
	}
	if (capn_setp(r, 0, nul()))
		bad(name);
	for (sg = c.seglist; sg; sg = sg->next) {
		size_t k;

		h ^= sg->len;
		h *= 1099511628211ull;
		if (sg->len % 8)
			bad(name);
		for (k = 0; k + 8 <= sg->len; k += 8) {
			uint64_t v;
			unsigned b;

			memcpy(&v, sg->data + k, 8);
			/* 1.4.0 leaves the offset-one landing word.
			 * The segment holds that word little-endian. */
			v = capn_flip64(v);
			if (v != 0 && v != 0x0001000800000000ull)
				bad(name);
			for (b = 0; b < 8; b++) {
				h ^= (unsigned char) sg->data[k + b];
				h *= 1099511628211ull;
			}
		}
	}
	if (depth == 64 && h != want64)
		bad(name);
	if (depth == 1000 && h != want1000)
		bad(name);
	capn_free(&c);
}

static void comp336(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[336];
	int i;

	memset(b, 0xa5, sizeof b);
	put_word(b, lp(0, 7, 40));
	put_word(b + 8, sp(2, 20, 0));
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("c336");
	for (i = 0; i < 336; i++) {
		if ((unsigned char) b[i]) {
			bad("c336");
			break;
		}
	}
	capn_free(&c);
}

static void comp_ptrs(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[72];

	memset(b, 0xa5, sizeof b);
	put_word(b, lp(0, 7, 4));
	put_word(b + 8, sp(2, 1, 1));
	put_word(b + 24, sp(2, 1, 0));
	put_word(b + 40, sp(1, 1, 0));
	put_word(b + 64, 0x5a5a5a5a5a5a5a5aull);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("cptr");
	if (b[16] || b[32] || b[48] || b[56])
		bad("cptr");
	if ((unsigned char) b[64] != 0x5a)
		bad("cptr");
	capn_free(&c);
}

static void ovf29(int ptrs, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	char b[32];
	uint64_t tag = (0x1fffffffull << 2) | ((uint64_t) ptrs << 48);
	uint64_t slot = lp(0, 7, ptrs ? 4 : 1);

	if (!ptrs)
		tag |= (1ull << 32);
	memset(b, 0x5a, sizeof b);
	put_word(b, slot);
	put_word(b + 8, tag);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	if (!capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	{
		uint64_t got, exp;

		memcpy(&got, b, 8);
		exp = capn_flip64(slot);
		if (got != exp)
			bad(name);
		memcpy(&got, b + 8, 8);
		exp = capn_flip64(tag);
		if (got != exp)
			bad(name);
	}
	if ((unsigned char) b[16] != 0x5a || (unsigned char) b[24] != 0x5a)
		bad(name);
	capn_free(&c);
}

static void edge_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *fit = (char *) malloc(16);
	char *past = (char *) malloc(8);
	int i;

	if (!fit || !past) {
		bad("edge");
		free(fit);
		free(past);
		return;
	}
	memset(fit, 0xa5, 16);
	put_word(fit, sp(0, 1, 0));
	capn_init_malloc(&c);
	attach(&c, &seg, fit, 16);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("edge-fit");
	for (i = 0; i < 16; i++) {
		if (fit[i])
			bad("edge-fit");
	}
	capn_free(&c);
	memset(past, 0xa5, 8);
	put_word(past, fp(0, 8, 0));
	capn_init_malloc(&c);
	attach(&c, &seg, past, 8);
	capn_setp(capn_root(&c), 0, nul());
	capn_free(&c);
	free(fit);
	free(past);
}

static void far_hops(int hops, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	size_t words = (size_t) hops + 2u;
	char *b = (char *) malloc(words * 8u);
	int i;

	if (!b) {
		bad(name);
		return;
	}
	for (i = 0; i < hops; i++)
		put_word(b + (size_t) i * 8u, fp(0, (i + 1) * 8, 0));
	put_word(b + (size_t) hops * 8u, sp(0, 1, 0));
	memset(b + ((size_t) hops + 1u) * 8u, 0xa5, 8);
	capn_init_malloc(&c);
	attach(&c, &seg, b, words * 8u);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	if (b[((size_t) hops + 1u) * 8u])
		bad(name);
	capn_free(&c);
	free(b);
}

static void far_cycle(int n, const char *name)
{
	struct capn c;
	struct capn_segment seg[8];
	char buf[8][16];
	int i;

	if (n == 1) {
		char *b;
		pid_t pid;
		int st = 0;
		uint64_t w = fp(0, 0, 0);

		b = (char *) mmap(NULL, 16, PROT_READ | PROT_WRITE,
				MAP_SHARED | MAP_ANONYMOUS, -1, 0);
		if (b == MAP_FAILED) {
			bad(name);
			return;
		}
		memset(b, 0x5a, 16);
		put_word(b, w);
		pid = fork();
		if (pid == 0) {
			struct capn cc;
			struct capn_segment sg;

			capn_init_malloc(&cc);
			attach(&cc, &sg, b, 16);
			capn_setp(capn_root(&cc), 0, nul());
			_exit(0);
		}
		if (pid < 0 || waitpid(pid, &st, 0) < 0 ||
		    !WIFEXITED(st) || WEXITSTATUS(st) != 0)
			bad(name);
		if (get_word(b) != w || (unsigned char) b[8] != 0x5a)
			bad(name);
		munmap(b, 16);
		return;
	}
	capn_init_malloc(&c);
	for (i = 0; i < n; i++) {
		int nxt = (i + 1) % n;

		memset(buf[i], 0x5a, 16);
		put_word(buf[i], fp(nxt, 0, 0));
		attach(&c, &seg[i], buf[i], 16);
	}
	/* A far cycle faults in 1.4.0 and the lease.
	 * The words stay and the call returns -1.
	 */
	if (capn_setp(capn_root(&c), 0, nul()) == 0)
		bad(name);
	for (i = 0; i < n; i++) {
		int nxt = (i + 1) % n;

		if (get_word(buf[i]) != fp(nxt, 0, 0))
			bad(name);
		if ((unsigned char) buf[i][8] != 0x5a)
			bad(name);
	}
	capn_free(&c);
}

static void expect_words(const char *name, const char *b, int words,
		const int *live, int nlive)
{
	int i, k, stay;

	for (i = 0; i < words; i++) {
		stay = 0;
		for (k = 0; k < nlive; k++) {
			if (live[k] == i)
				stay = 1;
		}
		if (stay) {
			if (!isa(b + i * 8, 8, 0xa5))
				bad(name);
		} else if (!isa(b + i * 8, 8, 0)) {
			bad(name);
		}
	}
}

/* Segment is `words` long.
 * The next word is a canary outside the segment.
 */
static void image_row(const char *name, void (*fill)(char *), int words,
		const int *live, int nlive)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	memset(b, 0xa5, (size_t) words * 8u);
	fill(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	expect_words(name, b, words, live, nlive);
	if (!isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(b);
}

/* The filled words stay and the call returns -1. */
static void image_fail(const char *name, void (*fill)(char *), int words)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	char *snap;
	int i;

	if (!b) {
		bad(name);
		return;
	}
	snap = (char *) malloc((size_t) words * 8u);
	if (!snap) {
		bad(name);
		free(b);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	memset(b, 0xa5, (size_t) words * 8u);
	fill(b);
	memcpy(snap, b, (size_t) words * 8u);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	if (capn_setp(capn_root(&c), 0, nul()) == 0 ||
	    memcmp(b, snap, (size_t) words * 8u))
		bad(name);
	(void) i;
	if (!isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(snap);
	free(b);
}

static void fill_farpad(char *p)
{
	put_word(p, sp(0, 3, 1));
	put_word(p + 32, fp(0, 8, 0));
	put_word(p + 8, sp(4, 1, 0));
}
static void fill_farin(char *p)
{
	put_word(p, sp(0, 3, 1));
	put_word(p + 32, sp(-4, 0, 1));
	put_word(p + 8, fp(0, 24, 0));
	put_word(p + 24, sp(1, 1, 0));
}
static void fill_back(char *p)
{
	put_word(p, sp(0, 2, 1));
	put_word(p + 24, sp(-3, 0, 1));
	put_word(p + 8, sp(2, 1, 0));
}
static void fill_far1(char *p)
{
	put_word(p, sp(0, 1, 1));
	put_word(p + 16, fp(0, 8, 0));
	put_word(p + 8, sp(2, 1, 0));
}
static void fill_ov1(char *p)
{
	put_word(p, sp(0, 1, 1));
	put_word(p + 16, sp(-2, 0, 1));
	put_word(p + 8, sp(1, 1, 0));
}
static void fill_s12(char *p)
{
	put_word(p, sp(0, 2, 1));
	put_word(p + 24, sp(-3, 0, 1));
	put_word(p + 8, sp(2, 1, 0));
}
static void fill_order(char *p, int n)
{
	put_word(p, sp(0, n, 1));
	put_word(p + (n + 1) * 8, fp(0, 8, 0));
	put_word(p + 8, sp(n, 1, 0));
}
static void fill_o1(char *p) { fill_order(p, 1); }
static void fill_o2(char *p) { fill_order(p, 2); }
static void fill_o4(char *p) { fill_order(p, 4); }
static void fill_o8(char *p) { fill_order(p, 8); }
static void fill_two(char *p)
{
	put_word(p, sp(0, 2, 2));
	put_word(p + 24, fp(0, 8, 0));
	put_word(p + 8, sp(4, 1, 0));
	put_word(p + 32, sp(0, 1, 0));
}
static void fill_ccan(char *p)
{
	put_word(p, lp(0, 7, 1));
	put_word(p + 8, (2ull << 2) | (1ull << 32));
}
static void fill_cptr(char *p)
{
	put_word(p, lp(0, 7, 1));
	put_word(p + 8, sp(2, 0, 1));
	put_word(p + 16, sp(2, 1, 0));
	put_word(p + 24, sp(2, 1, 0));
}
static void fill_cross(char *p)
{
	put_word(p, lp(0, 7, 4));
	put_word(p + 8, sp(2, 1, 1));
	put_word(p + 16, sp(3, 1, 0));
	put_word(p + 24, 0);
	put_word(p + 40, sp(-4, 0, 1));
}
static void fill_dfar(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, fp(0, 16, 0));
	put_word(p + 16, sp(0, 0, 1));
	put_word(p + 24, sp(0, 1, 0));
}
static void fill_past_st(char *p)
{
	put_word(p, sp(0, 20, 0));
}
static void fill_past_df(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, fp(0, 24, 0));
	put_word(p + 16, sp(0, 20, 0));
}
static void fill_list31(char *p)
{
	int i;

	put_word(p, lp(0, 7, 62));
	put_word(p + 8, sp(31, 1, 1));
	for (i = 0; i < 31; i++) {
		int pw = 3 + i * 2;
		int tw = 64 + i;

		put_word(p + pw * 8, sp(tw - pw - 1, 1, 0));
	}
}

static void exact64(const char *name, void (*fill)(char *))
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc(64);
	int i;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0xa5, 64);
	fill(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, 64);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	for (i = 0; i < 64; i++) {
		if (b[i])
			bad(name);
	}
	capn_free(&c);
	free(b);
}

/* The pointer word is cleared.
 * The out of range body stays.
 */
static void exact_head(const char *name, void (*fill)(char *))
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc(64);

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0xa5, 64);
	fill(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, 64);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	if (!isa(b, 8, 0) || !isa(b + 8, 56, 0xa5))
		bad(name);
	capn_free(&c);
	free(b);
}

static void nest_ovf_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[32], saved[32];
	uint64_t tag = (0x1fffffffull << 2) | (1ull << 48);

	memset(b, 0x5a, sizeof b);
	put_word(b, sp(0, 0, 1));
	put_word(b + 8, lp(0, 7, 4));
	put_word(b + 16, tag);
	memcpy(saved, b, sizeof b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	if (!capn_setp(capn_root(&c), 0, nul()))
		bad("nest-ovf");
	if (memcmp(b, saved, sizeof b))
		bad("nest-ovf");
	capn_free(&c);
}

static void image_rows(void)
{
	static const int farpad_live[] = {5, 7};
	static const int farin_live[] = {6, 7};
	static const int back_live[] = {5, 6, 7};
	static const int far1_live[] = {3, 5};
	static const int ov1_live[] = {4, 5};
	static const int s12_live[] = {5};
	static const int o1_live[] = {4};
	static const int o2_live[] = {5};
	static const int o4_live[] = {7};
	static const int o8_live[] = {11};
	static const int two_live[] = {7};
	static const int ccan_live[] = {4, 5};
	static const int cptr_live[] = {4, 7};
	static const int cross_live[] = {7};
	static const int dfar_live[] = {5, 6, 7};
	static const int list_live[] = {95};

	image_row("farpad-d3", fill_farpad, 8, farpad_live, 2);
	image_row("far-in-data", fill_farin, 8, farin_live, 2);
	image_row("back-into-data", fill_back, 8, back_live, 3);
	image_row("far-1data", fill_far1, 6, far1_live, 2);
	image_row("ov1", fill_ov1, 6, ov1_live, 2);
	image_row("s12", fill_s12, 6, s12_live, 1);
	image_row("order1", fill_o1, 5, o1_live, 1);
	image_row("order2", fill_o2, 6, o2_live, 1);
	image_row("order4", fill_o4, 8, o4_live, 1);
	image_row("order8", fill_o8, 12, o8_live, 1);
	image_row("two-ptr", fill_two, 8, two_live, 1);
	image_row("comp-canary", fill_ccan, 6, ccan_live, 2);
	image_row("comp-short-ptr", fill_cptr, 8, cptr_live, 2);
	image_row("comp-cross", fill_cross, 8, cross_live, 1);
	image_row("dfar-ov", fill_dfar, 8, dfar_live, 3);
	{
		static const int past_live[] = {1, 2, 3, 4, 5, 6, 7};

		image_row("past-struct", fill_past_st, 8, past_live, 7);
	}
	image_row("past-dfar", fill_past_df, 8, NULL, 0);
	exact_head("past-exact", fill_past_st);
	exact64("past-dfar-exact", fill_past_df);
	image_row("list31", fill_list31, 96, list_live, 1);
	nest_ovf_row();
}

static void off1_row(int n, const char *name);
static void spine_long(int n, const char *name);
static void p3_row(int n, const char *name);

/* n zero-data one-pointer structs, then one data word. */
static void long_chain(int n, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	size_t words = (size_t) n + 2u;
	char *b = (char *) malloc(words * 8u);
	int i;

	if (!b) {
		bad(name);
		return;
	}
	for (i = 0; i < n; i++)
		put_word(b + (size_t) i * 8u, sp(0, 0, 1));
	put_word(b + (size_t) n * 8u, sp(0, 1, 0));
	memset(b + ((size_t) n + 1u) * 8u, 0xa5, 8);
	capn_init_malloc(&c);
	attach(&c, &seg, b, words * 8u);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	if (b[((size_t) n + 1u) * 8u])
		bad(name);
	capn_free(&c);
	free(b);
}

static void deep_cheap(void)
{
	chain_row(170, "d170");
	chain_row(200, "d200");
	spine_row(160, 1, "sp160");
	spine_row(170, 1, "sp170");
	spine_row(200, 0, "sp200");
	plist_row(161, "pl161");
	plist_row(300, "pl300");
	hash_row(63);
	hash_row(64);
	hash_row(65);
	hash_row(66);
	hash_row(128);
	hash_row(256);
	hash_row(512);
	comp336();
	comp_ptrs();
	ovf29(0, "ovf29");
	ovf29(1, "ovf29p");
	edge_row();
	far_hops(8, "far8");
	far_cycle(1, "fc1");
	far_cycle(2, "fc2");
	far_cycle(3, "fc3");
	far_cycle(4, "fc4");
	far_cycle(5, "fc5");
	far_cycle(6, "fc6");
	far_cycle(7, "fc7");
	far_cycle(8, "fc8");
}

static void deep_long(void)
{
	chain_row(659, "d659");
	chain_row(1000, "d1000");
	plist_row(8000, "pl8000");
	hash_row(1000);
	far_hops(8000, "far8000");
	long_chain(8000, "chain8000");
	off1_row(8000, "off1-8000");
	spine_long(8000, "spine8000");
	p3_row(8000, "p3-8000");
}

static void *deep_thread(void *p)
{
	(void) p;
	deep_cheap();
	return NULL;
}

static void fill_dfar_short(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, 0x02);
}
static void fill_list10(char *p) { put_word(p, 0x5500000001ull); }
static void fill_byte100(char *p) { put_word(p, 0x0000032200000001ull); }
static void fill_raw82(char *p) { put_word(p, 0x8200000001ull); }
static void fill_byte9(char *p) { put_word(p, lp(0, 2, 9)); }
static void fill_bit80(char *p) { put_word(p, lp(0, 1, 80)); }
static void fill_two8(char *p) { put_word(p, lp(0, 3, 8)); }
static void fill_four6(char *p) { put_word(p, lp(0, 4, 6)); }
static void fill_eight4(char *p) { put_word(p, lp(0, 5, 4)); }
static void fill_dfar_list(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, fp(0, 24, 0));
	put_word(p + 16, lp(0, 5, 10));
}
static void fill_sfar(char *p)
{
	put_word(p, sp(0, 0, 1));
	put_word(p + 8, fp(0, 64, 0));
}

/* A struct pointer whose data word is an earlier pointer.
 * 1.4.0 keeps that pointer word and the byte after it.
 */
static void back_edge_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc(32);
	uint64_t w1 = 0x00000001fffffff8ull;
	uint64_t got;

	if (!b) {
		bad("back-edge");
		return;
	}
	memset(b, 0xa5, 24);
	memset(b + 24, 0x5a, 8);
	put_word(b, 0x0001000000000000ull);
	put_word(b + 8, w1);
	capn_init_malloc(&c);
	attach(&c, &seg, b, 32);
	seg.len = 24;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("back-edge");
	memcpy(&got, b + 8, 8);
	if (capn_flip64(got) != w1 || !isa(b, 8, 0) || !isa(b + 16, 8, 0xa5) ||
	    !isa(b + 24, 8, 0x5a))
		bad("back-edge");
	capn_free(&c);
	free(b);
}

/* A long side chain clears with the two copy stacks. */
static void grow_fail_row(void)
{
	struct capn c;
	capn_ptr r, s;
	struct capn_segment *sg;
	char *snap;
	size_t slen = 0, off = 0;
	int i, rc, same = 1;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad("grow-fail");
		capn_free(&c);
		return;
	}
	for (i = 1; i < 48; i++) {
		capn_ptr nxt = capn_new_struct(s.seg, 0, 2);
		capn_ptr mid = capn_new_struct(s.seg, 8, 1);
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);

		if (!nxt.data || !mid.data || !leaf.data) {
			bad("grow-fail");
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		memset(mid.data, 0xa5, 8);
		capn_setp(mid, 0, leaf);
		capn_setp(s, 0, nxt);
		capn_setp(s, 1, mid);
		s = nxt;
	}
	for (sg = c.seglist; sg; sg = sg->next)
		slen += sg->len;
	snap = (char *) malloc(slen);
	if (!snap) {
		bad("grow-fail");
		capn_free(&c);
		return;
	}
	for (sg = c.seglist; sg; sg = sg->next) {
		memcpy(snap + off, sg->data, sg->len);
		off += sg->len;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
#endif
	off = 0;
	for (sg = c.seglist; sg; sg = sg->next) {
		if (memcmp(snap + off, sg->data, sg->len))
			same = 0;
		off += sg->len;
	}
	if (rc != 0 || same)
		bad("grow-fail");
	else
		no_a5("grow-fail", &c);
	free(snap);
	capn_free(&c);
}

/* 200 list elements stay in the one list frame.
 * The clear allocates the two copy stacks and allocates no frame.
 * Element zero's child writes zero over that element's pointer word.
 * The child's data word stays.
 */
static void list_frame_row(void)
{
	struct capn c;
	capn_ptr r, L, el0, body, held = nul();
	char *b1, *slot;
	uint64_t w1, w2;
	ptrdiff_t off, coff;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	L = capn_new_struct_list(r.seg, 200, 8, 1);
	if (!L.data) {
		bad("list-frames");
		capn_free(&c);
		return;
	}
	el0 = capn_getp(L, 0, 0);
	body = capn_new_struct(el0.seg ? el0.seg : r.seg, 24, 0);
	if (!el0.data || !body.data) {
		bad("list-frames");
		capn_free(&c);
		return;
	}
	memset(el0.data, 0xa5, 8);
	b1 = body.data;
	memset(b1, 0xa5, 24);
	slot = el0.data + 8;
	off = (b1 - slot) / 8 - 1;
	coff = (slot - (b1 + 8)) / 8 - 1;
	put_word(slot, ((uint64_t) (uint32_t) off << 2) |
		(1ull << 32) | (2ull << 48));
	put_word(b1 + 8, ((uint64_t) (uint32_t) coff << 2) | (1ull << 32));
	put_word(b1 + 16, 0);
	for (i = 1; i < 200; i++) {
		capn_ptr el = capn_getp(L, i, 0);
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (el.data)
			memset(el.data, 0xa5, 8);
		if (leaf.data)
			memset(leaf.data, 0xa5, 8);
		if (leaf.data)
			capn_setp(el, 0, leaf);
		if (i == 1)
			held = leaf;
	}
	if (!held.data || capn_setp(r, 0, L)) {
		bad("list-frames");
		capn_free(&c);
		return;
	}
	memcpy(&w1, b1, 8);
	memcpy(&w2, b1 + 8, 8);
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (rc || malloc_calls != 2))
		bad("list-frames");
#else
	if (rc)
		bad("list-frames");
#endif
	if (rc)
		bad("list-frames");
	if (memcmp(b1, &w1, 8) || memcmp(b1 + 8, &w2, 8))
		bad("list-frames");
	capn_free(&c);
}

static void fill_adj(char *p)
{
	put_word(p + 0, 0x0001000100000000ull);
	put_word(p + 8, 0x0000000100000010ull);
	put_word(p + 16, 0x0001000100000000ull);
	put_word(p + 32, 0x0aull);
}
static void fill_f8w19(char *p)
{
	put_word(p + 0, 0x0001000800000000ull);
	put_word(p + 24, 0x000000010000003cull);
	put_word(p + 72, 0x0001000800000000ull);
	put_word(p + 18 * 8, 0x1aull);
}
static void fill_f8w20(char *p)
{
	put_word(p + 0, 0x0001000800000000ull);
	put_word(p + 8, 0x0000000100000048ull);
	put_word(p + 72, 0x0001000800000000ull);
	put_word(p + 18 * 8, 0x0aull);
}
static void fill_ten(char *p)
{
	put_word(p + 0, 0x0001000200000000ull);
	put_word(p + 8, 0x000000010000001cull);
	put_word(p + 16, 0x5555555555555555ull);
	put_word(p + 24, 0x0001000000000000ull);
	put_word(p + 32, 0x0001000000000000ull);
	put_word(p + 40, 0x000000000000000aull);
}
static void fill_b48(char *p)
{
	put_word(p + 0, 0x0001000100000000ull);
	put_word(p + 8, 0x000000010000000cull);
	put_word(p + 16, 0x0001000000000000ull);
	put_word(p + 24, 0x000000000000000aull);
}
static void fill_deep8(char *p)
{
	put_word(p + 0, 0x0001000800000000ull);
	put_word(p + 8, 0x0000000100000070ull);
	put_word(p + 72, 0x0001000800000000ull);
	put_word(p + 18 * 8, 0x0001000800000000ull);
	put_word(p + 27 * 8, 0x0aull);
}
static void fill_dfar_pad(char *p)
{
	put_word(p + 0, 0x0001000200000000ull);
	put_word(p + 8, 0x32ull);
	put_word(p + 16, 0x0000000100000000ull);
	put_word(p + 24, 0x0eull);
}
static void fill_alias2(char *p)
{
	put_word(p + 0, 0x0002000100000000ull);
	put_word(p + 16, 0x00000001fffffff4ull);
	put_word(p + 24, 0);
}
static void fill_aempty(char *p)
{
	put_word(p + 0, 0x0002000000000000ull);
	put_word(p + 8, 0x00000001fffffff8ull);
	put_word(p + 16, 0x00000000fffffffcull);
}
static void fill_anull(char *p)
{
	put_word(p + 0, 0x0002000000000000ull);
	put_word(p + 8, 0x00000001fffffff8ull);
	put_word(p + 16, 0);
}
static void fill_a17(char *p)
{
	int i;

	put_word(p + 0, 0x0011000000000000ull);
	put_word(p + 8, 0x00000001fffffff8ull);
	for (i = 2; i < 18; i++)
		put_word(p + i * 8, 0);
}

struct keep {
	int idx;
	uint64_t val;
};

static uint64_t get_word(const char *p)
{
	uint64_t v;

	memcpy(&v, p, 8);
	return capn_flip64(v);
}

/* Words in keep stay at those values.
 * Every other word is zero.
 * The next word is a canary outside the segment.
 */
static void keep_row(const char *name, void (*fill)(char *), int words,
		const struct keep *k, int nk)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	int i, j, stay;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	memset(b, 0xa5, (size_t) words * 8u);
	fill(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	for (i = 0; i < words; i++) {
		stay = 0;
		for (j = 0; j < nk; j++) {
			if (k[j].idx == i) {
				stay = 1;
				if (get_word(b + i * 8) != k[j].val)
					bad(name);
			}
		}
		if (!stay && !isa(b + i * 8, 8, 0))
			bad(name);
	}
	if (!isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(b);
}

static void order_rows(void)
{
	static const int adj_live[] = {5, 7};
	static const int f19_live[] = {20, 21};
	static const int f20_live[] = {19, 21};
	static const int ten_live[] = {6, 7, 8};
	static const int b48_live[] = {4};
	static const int d8_live[] = {28, 29, 31};
	static const int df_live[] = {4, 5, 7};
	static const struct keep alias2_k[] = {
		{1, 0xa5a5a5a5a5a5a5a5ull},
		{2, 0x00000001fffffff4ull},
		{4, 0xa5a5a5a5a5a5a5a5ull}
	};
	static const struct keep aempty_k[] = {
		{1, 0x00000001fffffff8ull},
		{2, 0x00000000fffffffcull},
		{3, 0xa5a5a5a5a5a5a5a5ull}
	};
	static const struct keep anull_k[] = {
		{1, 0x00000001fffffff8ull},
		{3, 0xa5a5a5a5a5a5a5a5ull}
	};
	static const struct keep a17_k[] = {
		{1, 0x00000001fffffff8ull}
	};

	image_row("adj-tags", fill_adj, 8, adj_live, 2);
	image_row("f8-w19", fill_f8w19, 22, f19_live, 2);
	image_row("f8-w20", fill_f8w20, 22, f20_live, 2);
	image_row("ten-pad", fill_ten, 10, ten_live, 3);
	image_row("b48", fill_b48, 6, b48_live, 1);
	image_row("deep8", fill_deep8, 32, d8_live, 3);
	image_row("dfar-pad", fill_dfar_pad, 8, df_live, 3);
	keep_row("alias2", fill_alias2, 5, alias2_k, 3);
	keep_row("alias-empty", fill_aempty, 4, aempty_k, 3);
	keep_row("alias-null", fill_anull, 4, anull_k, 2);
	keep_row("alias17", fill_a17, 18, a17_k, 1);
}

/* 31 structs of 8 data bytes and two pointers.
 * The last pointer is a far to a one-word payload.
 * A finished clear zeroes that payload.
 * A failed grow leaves the message bytes unchanged.
 */
static void grow_d31_row(void)
{
	struct capn c;
	struct capn_segment seg1, *sg;
	capn_ptr r, s;
	char farseg[16], *snap;
	size_t slen = 0, off = 0;
	int i, id, rc, same = 1;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 8, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad("grow-d31");
		capn_free(&c);
		return;
	}
	for (i = 1; i < 31; i++) {
		capn_ptr nxt = capn_new_struct(s.seg, 8, 2);

		if (!nxt.data || !s.data) {
			bad("grow-d31");
			capn_free(&c);
			return;
		}
		memset(s.data, 0xa5, 8);
		capn_setp(s, 0, nxt);
		s = nxt;
	}
	if (!s.data) {
		bad("grow-d31");
		capn_free(&c);
		return;
	}
	memset(s.data, 0xa5, 8);
	memset(farseg, 0xa5, sizeof farseg);
	put_word(farseg, 1ull << 32);
	memset(&seg1, 0, sizeof seg1);
	seg1.data = farseg;
	seg1.len = 16;
	seg1.cap = 16;
	capn_append_segment(&c, &seg1);
	id = 0;
	for (sg = c.seglist; sg && sg != &seg1; sg = sg->next)
		id++;
	put_word(s.data + 8, 2ull | ((uint64_t) id << 32));
	for (sg = c.seglist; sg; sg = sg->next)
		slen += sg->len;
	snap = (char *) malloc(slen);
	if (!snap) {
		bad("grow-d31");
		capn_free(&c);
		return;
	}
	for (sg = c.seglist; sg; sg = sg->next) {
		memcpy(snap + off, sg->data, sg->len);
		off += sg->len;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
#endif
	if (rc == 0) {
		if ((unsigned char) farseg[8] != 0)
			bad("grow-d31");
		no_a5("grow-d31", &c);
	} else if (rc == -1) {
		off = 0;
		for (sg = c.seglist; sg; sg = sg->next) {
			if (memcmp(snap + off, sg->data, sg->len))
				same = 0;
			off += sg->len;
		}
		if ((unsigned char) farseg[8] != 0xa5)
			same = 0;
		if (!same)
			bad("grow-d31");
	} else {
		bad("grow-d31");
	}
	free(snap);
	capn_free(&c);
}

/* Twenty two-pointer structs.
 * The deepest data byte is cleared.
 */
static void depth20_row(void)
{
	struct capn c;
	capn_ptr r, s, leaf;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad("d20");
		capn_free(&c);
		return;
	}
	for (i = 1; i < 20; i++) {
		capn_ptr nxt = capn_new_struct(r.seg, 0, 2);
		capn_ptr side = capn_new_struct(r.seg, 8, 0);

		if (!nxt.data || !side.data) {
			bad("d20");
			capn_free(&c);
			return;
		}
		memset(side.data, 0xa5, 8);
		capn_setp(s, 0, nxt);
		capn_setp(s, 1, side);
		s = nxt;
	}
	leaf = capn_new_struct(r.seg, 8, 0);
	if (!leaf.data) {
		bad("d20");
		capn_free(&c);
		return;
	}
	memset(leaf.data, 0xa5, 8);
	capn_setp(s, 0, leaf);
	rc = capn_setp(r, 0, nul());
	if (rc || leaf.data[0] != 0)
		bad("d20");
	capn_free(&c);
}

static void heap_one(const char *name, int spine)
{
	struct capn c;
	capn_ptr r, s;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	if (spine) {
		s = capn_new_struct(r.seg, 0, 2);
		if (!s.data || capn_setp(r, 0, s)) {
			bad(name);
			capn_free(&c);
			return;
		}
		for (i = 1; i < 1000; i++) {
			capn_ptr nxt = capn_new_struct(r.seg, 0, 2);
			capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

			if (!nxt.data || !leaf.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			memset(leaf.data, 0xa5, 8);
			capn_setp(s, 0, nxt);
			capn_setp(s, 1, leaf);
			s = nxt;
		}
		{
			capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

			if (!leaf.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			memset(leaf.data, 0xa5, 8);
			capn_setp(s, 1, leaf);
		}
	} else {
		s = capn_new_struct(r.seg, 64, 1);
		if (!s.data || capn_setp(r, 0, s)) {
			bad(name);
			capn_free(&c);
			return;
		}
		for (i = 1; i < 1000; i++) {
			capn_ptr nxt = capn_new_struct(r.seg, 64, 1);

			if (!nxt.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			capn_setp(s, 0, nxt);
			s = nxt;
		}
		{
			capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

			if (!leaf.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			memset(leaf.data, 0xa5, 8);
			capn_setp(s, 0, leaf);
		}
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (rc || malloc_calls != 2 || malloc_bytes != 6336))
		bad(name);
	else if (under_vg() && rc)
		bad(name);
#else
	if (rc)
		bad(name);
#endif
	capn_free(&c);
}

static void fill_rev1a(char *p)
{
	put_word(p + 0, 0x0002000000000000ull);
	put_word(p + 8, 0x0001000000000010ull);
	put_word(p + 16, 0x00000001fffffff4ull);
	put_word(p + 48, 0);
}
static void fill_rev1b(char *p)
{
	int i;

	put_word(p + 0, 0x0002000000000000ull);
	put_word(p + 8, 0x0003000000000008ull);
	put_word(p + 16, 0x00000001fffffff4ull);
	for (i = 3; i <= 6; i++)
		put_word(p + i * 8, 0);
}
static void fill_rev1c(char *p)
{
	put_word(p + 0, 0x0002000000000000ull);
	put_word(p + 8, 0x0001000000000010ull);
	put_word(p + 16, 0x00000002fffffff4ull);
	put_word(p + 48, 0);
}

/* The inner composite count does not fit the list maximum.
 * 1.4.0 clears the struct body word and returns -1.
 * The other words and the canary stay.
 */
static void rev7_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[7 * 8];
	int rc;

	memset(b, 0x5a, sizeof b);
	memset(b, 0xa5, 6 * 8);
	put_word(b, 0x0000001700000001ull);
	put_word(b + 8, 0x0001000000000008ull);
	put_word(b + 16, 0x0000000100000004ull);
	put_word(b + 24, 0x0000000f00000005ull);
	memset(b + 32, 0xa5, 8);
	put_word(b + 40, 0x0000000240000000ull);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	seg.len = 48;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != -1)
		bad("rev7");
	if (get_word(b) != 0x0000001700000001ull ||
	    get_word(b + 8) != 0x0001000000000008ull ||
	    get_word(b + 16) != 0x0000000100000004ull ||
	    get_word(b + 24) != 0x0000000f00000005ull ||
	    get_word(b + 32) != 0xa5a5a5a5a5a5a5a5ull ||
	    get_word(b + 40) != 0x0000000240000000ull)
		bad("rev7");
	if ((unsigned char) b[48] != 0x5a)
		bad("rev7");
	capn_free(&c);
}

static void word_zero(const char *name, const char *b, int idx)
{
	if (!isa(b + idx * 8, 8, 0))
		bad(name);
}

/* Far landing sits in an earlier struct's data.
 * The landing and the data word it names are cleared.
 */
static void rev2_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[57 * 8];
	int i;
	static const int z[] = {
		0, 9, 18, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 50
	};

	memset(b, 0x5a, sizeof b);
	memset(b, 0xa5, 56 * 8);
	put_word(b, sp(0, 8, 1));
	put_word(b + 9 * 8, sp(0, 8, 1));
	put_word(b + 18 * 8, 0xf2);
	put_word(b + 30 * 8, sp(0, 8, 1));
	put_word(b + 33 * 8, 0x0000000100000040ull);
	put_word(b + 39 * 8, 0x10a);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	seg.len = 56 * 8;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("rev2");
	for (i = 0; i < (int) (sizeof z / sizeof z[0]); i++)
		word_zero("rev2", b, z[i]);
	if (!isa(b + 19 * 8, 8, 0xa5) || (unsigned char) b[56 * 8] != 0x5a)
		bad("rev2");
	capn_free(&c);
}

static void off9_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[57 * 8];

	memset(b, 0x5a, sizeof b);
	memset(b, 0xa5, 56 * 8);
	put_word(b, sp(0, 8, 1));
	put_word(b + 9 * 8, sp(9, 1, 0));
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	seg.len = 56 * 8;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("off9");
	word_zero("off9", b, 19);
	if ((unsigned char) b[56 * 8] != 0x5a)
		bad("off9");
	capn_free(&c);
}

static void prefix24_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[25 * 8];
	int i;

	memset(b, 0x5a, sizeof b);
	memset(b, 0xa5, 24 * 8);
	put_word(b, sp(0, 30, 0));
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	seg.len = 24 * 8;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("pref24");
	word_zero("pref24", b, 0);
	for (i = 1; i < 24; i++) {
		if (get_word(b + i * 8) != 0xa5a5a5a5a5a5a5a5ull)
			bad("pref24");
	}
	if ((unsigned char) b[24 * 8] != 0x5a)
		bad("pref24");
	capn_free(&c);
}

static void rev8_row(void)
{
	struct capn c;
	struct capn_segment s0, s1;
	char a[21 * 8], b[15 * 8];
	int i;

	memset(a, 0x5a, sizeof a);
	memset(a, 0xa5, 20 * 8);
	memset(b, 0x5a, sizeof b);
	memset(b, 0xa5, 14 * 8);
	put_word(a, sp(0, 8, 1));
	put_word(a + 9 * 8, sp(0, 8, 1));
	put_word(a + 18 * 8, fp(1, 0, 0));
	put_word(b, sp(0, 8, 1));
	put_word(b + 9 * 8, sp(0, 0, 2));
	put_word(b + 10 * 8, 0);
	put_word(b + 11 * 8, 0);
	capn_init_malloc(&c);
	attach(&c, &s0, a, sizeof a);
	s0.len = 20 * 8;
	attach(&c, &s1, b, sizeof b);
	s1.len = 14 * 8;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("rev8");
	for (i = 0; i < 12; i++)
		word_zero("rev8", b, i);
	if (!isa(b + 12 * 8, 16, 0xa5))
		bad("rev8");
	capn_free(&c);
}

static void rev6_row(void)
{
	struct capn c;
	struct capn_segment s0, s1;
	char a[19 * 8], b[11 * 8];
	int i;

	memset(a, 0xa5, sizeof a);
	memset(b, 0xa5, sizeof b);
	put_word(a, sp(0, 8, 1));
	put_word(a + 9 * 8, sp(0, 8, 1));
	put_word(a + 18 * 8, fp(1, 0, 0));
	put_word(b, sp(0, 8, 1));
	put_word(b + 9 * 8, 0x0000004200000001ull);
	capn_init_malloc(&c);
	attach(&c, &s0, a, sizeof a);
	attach(&c, &s1, b, sizeof b);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("rev6");
	for (i = 0; i < 19 * 8; i++) {
		if (a[i])
			bad("rev6");
	}
	for (i = 0; i < 11 * 8; i++) {
		if (b[i])
			bad("rev6");
	}
	capn_free(&c);
}

/* Two packed 8-data structs, then a far to n more.
 * 161 leaves the old walk's landing full.
 * 160 is cleared.
 */
static void s8far_row(int n, const char *name)
{
	struct capn c;
	struct capn_segment s0, s1;
	size_t bytes = ((size_t) n * 9u + 1u) * 8u;
	char *b = (char *) malloc(bytes);
	char a[19 * 8];
	size_t i;

	if (!b) {
		bad(name);
		return;
	}
	memset(a, 0xa5, sizeof a);
	memset(b, 0xa5, bytes);
	put_word(a, sp(0, 8, 1));
	put_word(a + 9 * 8, sp(0, 8, 1));
	put_word(a + 18 * 8, fp(1, 0, 0));
	for (i = 0; i < (size_t) n; i++) {
		put_word(b + i * 72u, sp(0, 8, 1));
		put_word(b + i * 72u + 72u,
			i + 1u < (size_t) n ? sp(0, 8, 1) : 0);
	}
	capn_init_malloc(&c);
	attach(&c, &s0, a, sizeof a);
	attach(&c, &s1, b, bytes);
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	for (i = 0; i < bytes; i++) {
		if ((unsigned char) b[i] == 0xa5)
			bad(name);
	}
	capn_free(&c);
	free(b);
}

/* Segment 0 holds two 8-data structs and a far.
 * Each later segment is one 8-data struct whose pointer is a far.
 * All 26 are cleared.
 */
static void hops_row(void)
{
	enum { N = 26 };
	struct capn c;
	struct capn_segment seg[N];
	char z0[19 * 8];
	char buf[N][10 * 8];
	int i, k;

	capn_init_malloc(&c);
	memset(z0, 0xa5, sizeof z0);
	put_word(z0, sp(0, 8, 1));
	put_word(z0 + 9 * 8, sp(0, 8, 1));
	put_word(z0 + 18 * 8, fp(1, 0, 0));
	attach(&c, &seg[0], z0, sizeof z0);
	for (i = 1; i < N; i++) {
		memset(buf[i], 0xa5, 10 * 8);
		put_word(buf[i], sp(0, 8, 1));
		if (i + 1 < N)
			put_word(buf[i] + 9 * 8, fp(i + 1, 0, 0));
		else
			put_word(buf[i] + 9 * 8, 0);
		attach(&c, &seg[i], buf[i], 10 * 8);
	}
	if (capn_setp(capn_root(&c), 0, nul()))
		bad("hops26");
	for (i = 0; i < (int) sizeof z0; i++) {
		if ((unsigned char) z0[i] == 0xa5)
			bad("hops26");
	}
	for (i = 1; i < N; i++) {
		for (k = 0; k < 10 * 8; k++) {
			if ((unsigned char) buf[i][k] == 0xa5)
				bad("hops26");
		}
	}
	capn_free(&c);
}

/* 0-data 2-pointer chain.
 * Pointer 1 is an 8-byte 1-pointer struct.
 * The last pointer 0 is a 3-element composite.
 * A copy-stack allocation failure returns -1.
 * Every byte stays unchanged.
 * A later limit clears the chain.
 */
static void grow_shape(int depth, int limit, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	struct capn_segment *sg;
	char *snap;
	size_t slen = 0, off = 0;
	int i, rc, same = 1;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < depth; i++) {
		capn_ptr nxt = capn_new_struct(s.seg, 0, 2);
		capn_ptr mid = capn_new_struct(s.seg, 8, 1);
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);

		if (!nxt.data || !mid.data || !leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0x5a, 8);
		memset(mid.data, 0xa5, 8);
		capn_setp(mid, 0, leaf);
		capn_setp(s, 0, nxt);
		capn_setp(s, 1, mid);
		s = nxt;
	}
	{
		capn_ptr list = capn_new_struct_list(s.seg, 3, 0, 1);
		capn_ptr a = capn_new_struct(s.seg, 8, 0);
		capn_ptr b = capn_new_struct(s.seg, 8, 0);

		if (!list.data || !a.data || !b.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(a.data, 0xa5, 8);
		memset(b.data, 0xa5, 8);
		if (capn_setp(list, 0, a) || capn_setp(list, 1, b) ||
		    capn_setp(s, 0, list)) {
			bad(name);
			capn_free(&c);
			return;
		}
	}
	for (sg = c.seglist; sg; sg = sg->next)
		slen += sg->len;
	snap = (char *) malloc(slen);
	if (!snap) {
		bad(name);
		capn_free(&c);
		return;
	}
	off = 0;
	for (sg = c.seglist; sg; sg = sg->next) {
		memcpy(snap + off, sg->data, sg->len);
		off += sg->len;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_limit = limit;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
	malloc_limit = 2;
	if (under_vg()) {
		if (rc)
			bad(name);
		free(snap);
		capn_free(&c);
		return;
	}
#else
	if (rc)
		bad(name);
	free(snap);
	capn_free(&c);
	return;
#endif
	off = 0;
	for (sg = c.seglist; sg; sg = sg->next) {
		if (memcmp(snap + off, sg->data, sg->len))
			same = 0;
		off += sg->len;
	}
	if (limit < 2) {
		if (rc != -1 || !same)
			bad(name);
	} else if (rc != 0 || same) {
		bad(name);
	}
	free(snap);
	capn_free(&c);
}

static void s26_rows(void)
{
	static const struct keep rev1a_k[] = {
		{1, 0x0001000000000010ull},
		{2, 0x00000001fffffff4ull},
		{3, 0xa5a5a5a5a5a5a5a5ull},
		{4, 0xa5a5a5a5a5a5a5a5ull},
		{5, 0xa5a5a5a5a5a5a5a5ull},
		{7, 0xa5a5a5a5a5a5a5a5ull}
	};
	static const struct keep rev1b_k[] = {
		{1, 0x0003000000000008ull},
		{2, 0x00000001fffffff4ull},
		{7, 0xa5a5a5a5a5a5a5a5ull}
	};
	static const struct keep rev1c_k[] = {
		{2, 0x00000002fffffff4ull},
		{3, 0xa5a5a5a5a5a5a5a5ull},
		{4, 0xa5a5a5a5a5a5a5a5ull},
		{5, 0xa5a5a5a5a5a5a5a5ull},
		{7, 0xa5a5a5a5a5a5a5a5ull}
	};
	int d;

	keep_row("rev1a", fill_rev1a, 8, rev1a_k, 6);
	keep_row("rev1b", fill_rev1b, 8, rev1b_k, 3);
	keep_row("rev1c", fill_rev1c, 8, rev1c_k, 5);
	rev7_row();
	rev2_row();
	off9_row();
	prefix24_row();
	rev8_row();
	rev6_row();
	s8far_row(160, "s8far-160");
	s8far_row(161, "s8far-161");
	hops_row();
	for (d = 30; d <= 40; d++) {
		char n0[24], n1[24], n2[24];

		sprintf(n0, "grow0-%d", d);
		sprintf(n1, "grow-%d", d);
		sprintf(n2, "grow2-%d", d);
		if (d == 30 || d == 33)
			grow_shape(d, 0, n0);
		grow_shape(d, 2, n1);
		grow_shape(d, 3, n2);
	}
	grow_shape(66, 2, "grow-66");
	grow_shape(67, 2, "grow-67");
	grow_shape(100, 2, "grow-100");
}

struct zr { int lo, hi; };

/* Words in a zero range must be zero.
 * Every other word must stay the fill byte.
 * A far pad cleared too early leaves its target set.
 * That fails the zero range.
 */
static void range_row(const char *name, void (*fill)(char *), int words,
		const struct zr *z, int nz)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	int i, k, in;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	memset(b, 0xa5, (size_t) words * 8u);
	fill(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	for (i = 0; i < words; i++) {
		in = 0;
		for (k = 0; k < nz; k++) {
			if (i >= z[k].lo && i <= z[k].hi)
				in = 1;
		}
		if (in) {
			if (!isa(b + i * 8, 8, 0))
				bad(name);
		} else if (!isa(b + i * 8, 8, 0xa5)) {
			bad(name);
		}
	}
	if (!isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(b);
}

static void fill_rev2wide(char *p)
{
	put_word(p, sp(0, 8, 1));
	put_word(p + 9 * 8, sp(0, 8, 1));
	put_word(p + 18 * 8, 0xf2);
	put_word(p + 30 * 8, sp(0, 8, 1));
	put_word(p + 33 * 8, 0x0000000100000040ull);
	put_word(p + 39 * 8, 0x10a);
}
static void fill_simplewide(char *p)
{
	put_word(p, 0x0001000800000000ull);
	put_word(p + 9 * 8, 0x22);
	put_word(p + 4 * 8, 0x000000010000003cull);
}
static void fill_dfarwide(char *p)
{
	put_word(p, sp(0, 8, 1));
	put_word(p + 9 * 8, fp(0, 10 * 8, 1));
	put_word(p + 10 * 8, fp(0, 20 * 8, 0));
	put_word(p + 11 * 8, sp(0, 1, 0));
}
static void fill_negwide(char *p)
{
	put_word(p, sp(0, 12, 1));
	put_word(p + 13 * 8, sp(-4, 1, 0));
}
static void fill_cycle80(char *p)
{
	int i;

	for (i = 0; i < 80; i++)
		put_word(p + i * 8, fp(0, ((i + 1) % 80) * 8, 0));
}
static void fill_comp29(char *p)
{
	put_word(p, 0x0000001f00000001ull);
	put_word(p + 8, 0x000100007ffffffcull);
	put_word(p + 16, 0x0000000100000000ull);
}
static void fill_spine2(char *p)
{
	put_word(p, sp(1, 0, 2));
	put_word(p + 8, sp(1, 0, 2));
	put_word(p + 16, sp(0, 1, 0));
	memset(p + 24, 0xa5, 8);
	put_word(p + 24, sp(1, 0, 2));
	put_word(p + 32, 0);
	put_word(p + 40, sp(0, 1, 0));
	memset(p + 48, 0xa5, 8);
}

static void comp29_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc(5 * 8u);
	int rc;

	if (!b) {
		bad("comp29");
		return;
	}
	memset(b, 0x5a, 5 * 8u);
	memset(b, 0xa5, 4 * 8u);
	fill_comp29(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, 5 * 8u);
	seg.len = 4 * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != -1)
		bad("comp29");
	if (get_word(b) != 0x0000001f00000001ull ||
	    get_word(b + 8) != 0x000100007ffffffcull ||
	    get_word(b + 16) != 0x0000000100000000ull ||
	    !isa(b + 24, 8, 0xa5) || !isa(b + 32, 8, 0x5a))
		bad("comp29");
	capn_free(&c);
	free(b);
}

/* Every byte of a zero-data two-pointer spine is zero.
 * That includes each pointer word.
 */
static void spine_zero(int n, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	struct capn_segment *sg;
	int i;
	size_t k;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_struct(s.seg, 0, 2);
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);

		if (!nxt.data || !leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		capn_setp(s, 0, nxt);
		capn_setp(s, 1, leaf);
		s = nxt;
	}
	{
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);

		if (!leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		capn_setp(s, 1, leaf);
	}
	if (capn_setp(r, 0, nul()))
		bad(name);
	for (sg = c.seglist; sg; sg = sg->next) {
		for (k = 0; k < sg->len; k++) {
			if (sg->data[k]) {
				bad(name);
				capn_free(&c);
				return;
			}
		}
	}
	capn_free(&c);
}

static void fill_ov8(char *p)
{
	put_word(p, sp(0, 0, 2));
	put_word(p + 8, sp(0, 0, 2));
	put_word(p + 16, 0);
	put_word(p + 24, sp(3, 1, 0));
}

static void fill_sp16(char *p)
{
	int i;

	for (i = 0; i < 4; i++) {
		put_word(p + (4 * i) * 8, sp(0, 0, 2));
		put_word(p + (4 * i + 1) * 8, sp(1, 1, 0));
		if (i < 3)
			put_word(p + (4 * i + 2) * 8, sp(1, 0, 2));
		else
			put_word(p + (4 * i + 2) * 8, 0);
	}
}

static void fill_w10(char *p)
{
	put_word(p, 0x0001000000000000ull);
	put_word(p + 8, 0x0002000000000000ull);
	put_word(p + 16, 0);
	put_word(p + 24, 0x0002000000000000ull);
	put_word(p + 32, 0x0001000100000008ull);
	put_word(p + 40, 0);
	put_word(p + 56, 0x1111111111111111ull);
	put_word(p + 64, 0);
}

static void fill_null2(char *p)
{
	put_word(p, sp(0, 1, 2));
	put_word(p + 16, 0);
	put_word(p + 24, 0);
}

static void on_alarm(int sig)
{
	(void) sig;
}

/* The child runs the clear.
 * A walk that fails to return fails the row.
 * The buffer is shared so the parent sees the bytes.
 */
static void cycle_row(const char *name, void (*fill)(char *), int bytes)
{
	char *b, *snap;
	pid_t pid;
	int st = 0;
	struct sigaction sa;

	b = (char *) mmap(NULL, (size_t) bytes, PROT_READ | PROT_WRITE,
			MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (b == MAP_FAILED) {
		bad(name);
		return;
	}
	memset(b, 0xa5, (size_t) bytes);
	fill(b);
	snap = (char *) malloc((size_t) bytes);
	if (!snap) {
		bad(name);
		munmap(b, (size_t) bytes);
		return;
	}
	memcpy(snap, b, (size_t) bytes);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_alarm;
	sigaction(SIGALRM, &sa, NULL);
	pid = fork();
	if (pid == 0) {
		struct capn c;
		struct capn_segment seg;
		int rc;

#if ZERO_ASAN
		/* The sanitizer writes the expected fault on the child stream.
		 * That stream is discarded.
		 */
		{
			int sink;

			sink = open("/dev/null", O_WRONLY);
			if (sink >= 0) {
				dup2(sink, STDERR_FILENO);
				close(sink);
			}
		}
#endif
		capn_init_malloc(&c);
		attach(&c, &seg, b, (size_t) bytes);
		seg.len = (size_t) bytes;
		rc = capn_setp(capn_root(&c), 0, nul());
		capn_free(&c);
		free(snap);
		_exit(rc == 0 ? 2 : 0);
	}
	alarm(2);
	if (pid < 0 || waitpid(pid, &st, 0) < 0) {
		if (pid > 0) {
			kill(pid, SIGKILL);
			waitpid(pid, &st, 0);
		}
		alarm(0);
		bad(name);
	} else {
		alarm(0);
		if (!WIFEXITED(st) || WEXITSTATUS(st) != 0 ||
		    memcmp(b, snap, (size_t) bytes))
			bad(name);
	}
	free(snap);
	munmap(b, (size_t) bytes);
}

static void fill_cyc(char *p)
{
	put_word(p, sp(0, 1, 2));
	put_word(p + 8, 0xa5a5a5a5a5a5a5a5ull);
	put_word(p + 16, 0x00020001fffffff8ull);
	put_word(p + 24, 0);
}

static void fill_cyca(char *p)
{
	put_word(p, sp(0, 1, 2));
	put_word(p + 8, 0xa5a5a5a5a5a5a5a5ull);
	put_word(p + 16, 0);
	put_word(p + 24, 0x00020001fffffff8ull);
}

static void cycle_zero_row(const char *name, void (*fill)(char *), int bytes)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) bytes);
	int rc;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0xa5, (size_t) bytes);
	fill(b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) bytes);
	seg.len = (size_t) bytes;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || !isa(b, bytes, 0))
		bad(name);
	capn_free(&c);
	free(b);
}

static void fill_plcyc(char *p)
{
	put_word(p, 0x0000000e00000001ull);
	put_word(p + 8, 0x0000000efffffffdull);
}

/* Nine pointers.
 * Slot 0 is an 8-byte leaf.
 * Slot 1 is a 40-node chain whose continuation is slot 1.
 * The clear uses the two copy stacks.
 * The leaf data is zero.
 */
static void grow_slot_row(void)
{
	struct capn c;
	capn_ptr r, s, leaf, chain;
	struct capn_segment *sg;
	char *snap, *leafp;
	size_t slen = 0, off = 0;
	int i, rc, same = 1;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 9);
	leaf = capn_new_struct(r.seg, 8, 0);
	chain = capn_new_struct(r.seg, 0, 2);
	if (!s.data || !leaf.data || !chain.data ||
	    capn_setp(r, 0, s) || capn_setp(s, 0, leaf) ||
	    capn_setp(s, 1, chain)) {
		bad("grow-slot");
		capn_free(&c);
		return;
	}
	memset(leaf.data, 0xa5, 8);
	leafp = leaf.data;
	for (i = 1; i < 40; i++) {
		capn_ptr nxt = capn_new_struct(chain.seg, 0, 2);

		if (!nxt.data || capn_setp(chain, 1, nxt)) {
			bad("grow-slot");
			capn_free(&c);
			return;
		}
		chain = nxt;
	}
	for (sg = c.seglist; sg; sg = sg->next)
		slen += sg->len;
	snap = (char *) malloc(slen);
	if (!snap) {
		bad("grow-slot");
		capn_free(&c);
		return;
	}
	for (sg = c.seglist; sg; sg = sg->next) {
		memcpy(snap + off, sg->data, sg->len);
		off += sg->len;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
#endif
	if (rc || (leafp && (unsigned char) leafp[0] == 0xa5))
		bad("grow-slot");
#if !ZERO_ASAN
	if (!under_vg() && (malloc_calls != 2 || malloc_bytes != 6336))
		bad("grow-slot");
#endif
	(void) same;
	(void) snap;
	free(snap);
	capn_free(&c);
}

static void twop_fill(char *b, int n)
{
	int i;

	for (i = 0; i < n - 1; i++) {
		put_word(b + (size_t) (3 * i) * 8u, sp(0, 0, 2));
		put_word(b + (size_t) (3 * i + 1) * 8u, sp(1, 0, 2));
		put_word(b + (size_t) (3 * i + 2) * 8u, 0);
	}
	put_word(b + (size_t) (3 * (n - 1)) * 8u, sp(0, 1, 0));
	put_word(b + (size_t) (3 * (n - 1) + 1) * 8u, 0xa5a5a5a5a5a5a5a5ull);
}

static int twop_clear(char *b, int words)
{
	return isa(b, words * 8, 0) && isa(b + words * 8, 8, 0x5a);
}

/* Zero-data two-pointer chain.
 * The leaf word is the last word.
 * ms > 0 times the clear and fails when it exceeds that many milliseconds.
 * The child is killed if it is still running after 2 seconds.
 */
static void twop_row(int n, const char *name, int ms)
{
	int words = 3 * (n - 1) + 2;
	size_t bytes = (size_t) (words + 1) * 8u;

	if (ms > 0) {
		char *b;
		pid_t pid;
		int st = 0;
		struct sigaction sa;

		b = (char *) mmap(NULL, bytes, PROT_READ | PROT_WRITE,
				MAP_SHARED | MAP_ANONYMOUS, -1, 0);
		if (b == MAP_FAILED) {
			bad(name);
			return;
		}
		memset(b, 0x5a, bytes);
		twop_fill(b, n);
		memset(&sa, 0, sizeof sa);
		sa.sa_handler = on_alarm;
		sigaction(SIGALRM, &sa, NULL);
		pid = fork();
		if (pid == 0) {
			struct capn c;
			struct capn_segment seg;
			struct timespec t0, t1;
			long long us;
			int rc;

			capn_init_malloc(&c);
			attach(&c, &seg, b, bytes);
			seg.len = (size_t) words * 8u;
			clock_gettime(CLOCK_MONOTONIC, &t0);
			rc = capn_setp(capn_root(&c), 0, nul());
			clock_gettime(CLOCK_MONOTONIC, &t1);
			capn_free(&c);
			us = ((long long) t1.tv_sec - (long long) t0.tv_sec) *
				1000000ll +
				((long long) t1.tv_nsec - (long long) t0.tv_nsec) /
				1000ll;
			if (rc || !twop_clear(b, words) ||
			    us > (long long) ms * 1000ll)
				_exit(1);
			_exit(0);
		}
		alarm(2);
		if (pid < 0 || waitpid(pid, &st, 0) < 0) {
			if (pid > 0) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
			}
			alarm(0);
			bad(name);
		} else {
			alarm(0);
			if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
				bad(name);
		}
		munmap(b, bytes);
		return;
	}

	{
		struct capn c;
		struct capn_segment seg;
		char *b = (char *) malloc(bytes);

		if (!b) {
			bad(name);
			return;
		}
		memset(b, 0x5a, bytes);
		twop_fill(b, n);
		capn_init_malloc(&c);
		attach(&c, &seg, b, bytes);
		seg.len = (size_t) words * 8u;
		if (capn_setp(capn_root(&c), 0, nul()))
			bad(name);
		if (!twop_clear(b, words))
			bad(name);
		capn_free(&c);
		free(b);
	}
}

static void fill_nest56(char *p)
{
	put_word(p, lp(0, 7, 3));
	put_word(p + 8, sp(1, 0, 2));
	put_word(p + 16, sp(1, 1, 1));
	put_word(p + 24, 0);
	put_word(p + 32, 0xa5a5a5a5a5a5a5a5ull);
	put_word(p + 40, sp(0, 1, 0));
	put_word(p + 48, 0xa5a5a5a5a5a5a5a5ull);
}

static void fill_missseg(char *p)
{
	put_word(p, sp(0, 1, 2));
	put_word(p + 8, 0x1111111111111111ull);
	put_word(p + 16, sp(1, 1, 0));
	put_word(p + 24, fp(5, 0, 0));
	put_word(p + 32, 0x2222222222222222ull);
	put_word(p + 40, 0xa5a5a5a5a5a5a5a5ull);
}

static void fill_missfar(char *p)
{
	put_word(p, fp(1, 0, 0));
}

/* capn_setp returns -1 and the segment bytes stay. */
static void same_row(const char *name, void (*fill)(char *), int words)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	char *snap;
	int rc;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	memset(b, 0xa5, (size_t) words * 8u);
	fill(b);
	snap = (char *) malloc((size_t) words * 8u);
	if (!snap) {
		bad(name);
		free(b);
		return;
	}
	memcpy(snap, b, (size_t) words * 8u);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != -1 || memcmp(b, snap, (size_t) words * 8u) ||
	    !isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(snap);
	free(b);
}

/* Pointer list, one leaf, then a 40-pointer struct.
 * The clear uses the two copy stacks.
 * The leaf data is zero.
 */
static void list40_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *b, *snap;
	int i, rc;
	size_t n = 4096;

	b = (char *) malloc(n);
	snap = (char *) malloc(n);
	if (!b || !snap) {
		bad("list40");
		free(b);
		free(snap);
		return;
	}
	memset(b, 0xa5, n);
	put_word(b, lp(0, 6, 2));
	put_word(b + 8, sp(198, 1, 0));
	put_word(b + 16, sp(0, 0, 40));
	for (i = 0; i < 40; i++)
		put_word(b + (size_t) (3 + i) * 8u, sp(396, 1, 0));
	memcpy(snap, b, n);
	capn_init_malloc(&c);
	attach(&c, &seg, b, n);
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_limit = 2;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
#endif
	if (rc || (unsigned char) b[1600] == 0xa5)
		bad("list40");
#if !ZERO_ASAN
	if (!under_vg() && (malloc_calls != 2 || malloc_bytes != 6336))
		bad("list40");
#endif
	capn_free(&c);
	free(snap);
	free(b);
}

/* Offset-1 chain.
 * The gap between a tag and its body stays.
 */
static void off1_row(int n, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	size_t words = (size_t) n * 2u + 2u;
	char *b = (char *) malloc(words * 8u);
	int i, rc;

	if (!b) {
		bad(name);
		return;
	}
	for (i = 0; i < n; i++) {
		put_word(b + (size_t) (2 * i) * 8u, sp(1, 0, 1));
		put_word(b + (size_t) (2 * i + 1) * 8u, 0x1111111111111111ull);
	}
	put_word(b + (size_t) (2 * n) * 8u, sp(0, 1, 0));
	memset(b + ((size_t) n * 2u + 1u) * 8u, 0xa5, 8);
	capn_init_malloc(&c);
	attach(&c, &seg, b, words * 8u);
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (malloc_calls != 2 || malloc_bytes != 6336))
		bad(name);
#endif
	if (rc) {
		bad(name);
	} else {
		for (i = 0; i < n; i++) {
			if (get_word(b + (size_t) (2 * i) * 8u) ||
			    get_word(b + (size_t) (2 * i + 1) * 8u) !=
			    0x1111111111111111ull) {
				bad(name);
				break;
			}
		}
		if (get_word(b + (size_t) (2 * n) * 8u) ||
		    b[((size_t) n * 2u + 1u) * 8u])
			bad(name);
	}
	capn_free(&c);
	free(b);
}

/* Pointer list of one spine.
 * One leaf slot and one continue slot.
 */
static void spine_long(int n, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	size_t words = (size_t) n * 2u + 4u;
	size_t L = 1u + (size_t) (n - 1) * 2u;
	char *b = (char *) malloc(words * 8u);
	int i, rc;

	if (n < 2 || !b) {
		bad(name);
		free(b);
		return;
	}
	memset(b, 0, words * 8u);
	put_word(b, lp(0, 6, 1));
	for (i = 0; i < n - 1; i++) {
		put_word(b + (1u + (size_t) i * 2u) * 8u, sp(1, 0, 2));
		put_word(b + (2u + (size_t) i * 2u) * 8u, 0);
	}
	put_word(b + L * 8u, sp(1, 0, 2));
	put_word(b + (L + 1u) * 8u, 0);
	put_word(b + (L + 2u) * 8u, sp(1, 1, 0));
	put_word(b + (L + 3u) * 8u, 0);
	memset(b + (L + 4u) * 8u, 0xa5, 8);
	capn_init_malloc(&c);
	attach(&c, &seg, b, words * 8u);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || !isa(b, (int) words * 8, 0))
		bad(name);
	capn_free(&c);
	free(b);
}

/* Zero-data three-pointer chain.
 * The payload follows the last slots.
 */
static void p3_row(int n, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	size_t words = (size_t) n * 3u + 2u;
	size_t last = 1u + (size_t) (n - 1) * 3u;
	char *b = (char *) malloc(words * 8u);
	int i, rc;

	if (n < 1 || !b) {
		bad(name);
		free(b);
		return;
	}
	memset(b, 0, words * 8u);
	put_word(b, sp(0, 0, 3));
	for (i = 0; i < n - 1; i++) {
		size_t base = 1u + (size_t) i * 3u;

		put_word(b + base * 8u, sp(2, 0, 3));
		put_word(b + (base + 1u) * 8u, 0);
		put_word(b + (base + 2u) * 8u, 0);
	}
	put_word(b + last * 8u, sp(2, 1, 0));
	put_word(b + (last + 1u) * 8u, 0);
	put_word(b + (last + 2u) * 8u, 0);
	memset(b + (last + 3u) * 8u, 0xa5, 8);
	capn_init_malloc(&c);
	attach(&c, &seg, b, words * 8u);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || !isa(b, (int) words * 8, 0))
		bad(name);
	capn_free(&c);
	free(b);
}

/* A far pointer to a missing segment returns -1.
 * The bytes stay.
 */
static void missseg_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc(7 * 8u);
	char snap[6 * 8];
	int rc;

	if (!b) {
		bad("missseg");
		return;
	}
	memset(b, 0x5a, 7 * 8u);
	memset(b, 0xa5, 6 * 8u);
	fill_missseg(b);
	memcpy(snap, b, 6 * 8u);
	capn_init_malloc(&c);
	attach(&c, &seg, b, 7 * 8u);
	seg.len = 6 * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != -1 || memcmp(b, snap, 6 * 8u) || !isa(b + 48, 8, 0x5a))
		bad("missseg");
	capn_free(&c);
	free(b);
}

/* Shared buffer.
 * The child clears.
 * A walk that fails to return fails.
 */
static int alarm_setp(char *b, int bytes, int *rc_out)
{
	struct sigaction sa;
	pid_t pid;
	int st = 0;

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_alarm;
	sigaction(SIGALRM, &sa, NULL);
	pid = fork();
	if (pid == 0) {
		struct capn c;
		struct capn_segment seg;
		int rc;

		capn_init_malloc(&c);
		attach(&c, &seg, b, (size_t) bytes);
		rc = capn_setp(capn_root(&c), 0, nul());
		capn_free(&c);
		_exit(rc == 0 ? 0 : rc == -1 ? 1 : 2);
	}
	alarm(2);
	if (pid < 0 || waitpid(pid, &st, 0) < 0) {
		if (pid > 0) {
			kill(pid, SIGKILL);
			waitpid(pid, &st, 0);
		}
		alarm(0);
		return -1;
	}
	alarm(0);
	if (!WIFEXITED(st))
		return -1;
	if (WEXITSTATUS(st) == 0)
		*rc_out = 0;
	else if (WEXITSTATUS(st) == 1)
		*rc_out = -1;
	else
		*rc_out = 2;
	return 0;
}

static void farpad_row(const char *name, int words, uint64_t w0, uint64_t w2,
		uint64_t w4, int three)
{
	char *b;
	int rc = 2, i;

	b = (char *) mmap(NULL, (size_t) words * 8u, PROT_READ | PROT_WRITE,
			MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (b == MAP_FAILED) {
		bad(name);
		return;
	}
	memset(b, 0xa5, (size_t) words * 8u);
	put_word(b, w0);
	put_word(b + 16, w2);
	if (three)
		put_word(b + 32, w4);
	/* A far cycle faults in both clears.
	 * The far words stay.
	 */
	if (alarm_setp(b, words * 8, &rc) || rc == 0)
		bad(name);
	for (i = 0; i < words; i++) {
		int far = i == 0 || i == 2 || (three && i == 4);
		uint64_t want = 0xa5a5a5a5a5a5a5a5ull;

		if (i == 0)
			want = w0;
		else if (i == 2)
			want = w2;
		else if (three && i == 4)
			want = w4;
		if (far) {
			if (get_word(b + i * 8) != want)
				bad(name);
		} else if (!isa(b + i * 8, 8, 0xa5)) {
			bad(name);
		}
	}
	munmap(b, (size_t) words * 8u);
}

/* A far word whose pad is that same word returns failure.
 * The word stays.
 */
static void farself_row(void)
{
	char *b;
	pid_t pid;
	int st = 0;
	uint64_t w = fp(0, 16, 0);

	b = (char *) mmap(NULL, 32, PROT_READ | PROT_WRITE,
			MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (b == MAP_FAILED) {
		bad("farself");
		return;
	}
	memset(b, 0xa5, 32);
	put_word(b, w);
	put_word(b + 16, w);
	pid = fork();
	if (pid == 0) {
		struct capn c;
		struct capn_segment seg;

		capn_init_malloc(&c);
		attach(&c, &seg, b, 32);
		capn_setp(capn_root(&c), 0, nul());
		_exit(0);
	}
	if (pid < 0 || waitpid(pid, &st, 0) < 0 ||
	    !WIFEXITED(st) || WEXITSTATUS(st) != 0)
		bad("farself");
	if (get_word(b) != w || get_word(b + 16) != w)
		bad("farself");
	if (!isa(b + 8, 8, 0xa5) || !isa(b + 24, 8, 0xa5))
		bad("farself");
	munmap(b, 32);
}

/* Two zero-data structs whose slots are a leaf and a one-pointer struct. */
static void btree_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc(16 * 8u);
	int i, rc;
	static const int keep[] = {7, 8, 9, 14, 15};

	if (!b) {
		bad("btree2");
		return;
	}
	memset(b, 0xa5, 16 * 8u);
	put_word(b, sp(0, 0, 2));
	put_word(b + 8, sp(1, 0, 2));
	put_word(b + 16, sp(7, 0, 2));
	put_word(b + 24, sp(2, 1, 0));
	put_word(b + 32, sp(0, 0, 1));
	put_word(b + 40, 0);
	put_word(b + 48, 0x3333333333333333ull);
	put_word(b + 80, sp(2, 1, 0));
	put_word(b + 88, sp(0, 0, 1));
	put_word(b + 96, 0);
	put_word(b + 104, 0x4444444444444444ull);
	capn_init_malloc(&c);
	attach(&c, &seg, b, 16 * 8u);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc)
		bad("btree2");
	for (i = 0; i < 16; i++) {
		int k, held = 0;

		for (k = 0; k < 5; k++) {
			if (keep[k] == i)
				held = 1;
		}
		if (held) {
			if (!isa(b + i * 8, 8, 0xa5))
				bad("btree2");
		} else if (get_word(b + i * 8)) {
			bad("btree2");
		}
	}
	capn_free(&c);
	free(b);
}

/* The object starts one word before the segment.
 * The byte before it stays.
 * The in-segment overlap is zeroed through the object end.
 */
static void preseg_row(const char *name, uint64_t word)
{
	struct capn c;
	struct capn_segment seg;
	char *raw = (char *) malloc(48);
	int rc;

	if (!raw) {
		bad(name);
		return;
	}
	memset(raw, 0x5a, 48);
	memset(raw + 8, 0xa5, 32);
	put_word(raw + 8, word);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, 32);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || !isa(raw, 8, 0x5a) || get_word(raw + 8) ||
	    !isa(raw + 16, 24, 0xa5) || !isa(raw + 40, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(raw);
}

/* Three structs of 40 pointers.
 * The clear stays on the copy stacks.
 */
static void depth40_row(void)
{
	struct capn c;
	capn_ptr r, s, cur, leaf;
	int d, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 40);
	capn_setp(r, 0, s);
	cur = s;
	for (d = 1; d < 3; d++) {
		capn_ptr nxt = capn_new_struct(r.seg, 0, 40);

		if (!nxt.data) {
			bad("depth40");
			capn_free(&c);
			return;
		}
		capn_setp(cur, 0, nxt);
		cur = nxt;
	}
	leaf = capn_new_struct(r.seg, 8, 0);
	if (!leaf.data) {
		bad("depth40");
		capn_free(&c);
		return;
	}
	memset(leaf.data, 0xa5, 8);
	capn_setp(cur, 1, leaf);
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (rc || malloc_calls != 2 || malloc_bytes != 6336))
		bad("depth40");
	else if (under_vg() && rc)
		bad("depth40");
#else
	if (rc)
		bad("depth40");
#endif
	if (leaf.data[0])
		bad("depth40");
	capn_free(&c);
}

/* A struct body starts one word before the segment.
 * The pointer word becomes zero.
 * The bytes inside the segment stay.
 * The guard word stays.
 */
static void preptr_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *raw = (char *) malloc(56);
	int rc;

	if (!raw) {
		bad("preptr");
		return;
	}
	memset(raw, 0x5a, 56);
	put_word(raw + 8, sp(-2, 3, 1));
	put_word(raw + 16, 0x11);
	put_word(raw + 24, sp(0, 1, 0));
	put_word(raw + 32, 0x99);
	put_word(raw + 40, 0xa5a5a5a5a5a5a5a5ull);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, 40);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || !isa(raw, 8, 0x5a) || get_word(raw + 8) ||
	    get_word(raw + 16) != 0x11 ||
	    get_word(raw + 24) != sp(0, 1, 0) ||
	    get_word(raw + 32) != 0x99 ||
	    get_word(raw + 40) != 0xa5a5a5a5a5a5a5a5ull)
		bad("preptr");
	capn_free(&c);
	free(raw);
}

/* Four data words and one pointer, body starting one word early.
 * The pointer word becomes zero.
 * The other words stay.
 */
static void pre4_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *raw = (char *) malloc(40);
	int rc, i;

	if (!raw) {
		bad("pre4");
		return;
	}
	memset(raw, 0x5a, 40);
	memset(raw + 8, 0xa5, 24);
	put_word(raw + 8, sp(-2, 4, 1));
	put_word(raw + 32, 0);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, 32);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || !isa(raw, 8, 0x5a) || get_word(raw + 8))
		bad("pre4");
	for (i = 1; i < 3; i++) {
		if (get_word(raw + 8 + i * 8) != 0xa5a5a5a5a5a5a5a5ull)
			bad("pre4");
	}
	if (get_word(raw + 32))
		bad("pre4");
	capn_free(&c);
	free(raw);
}

/* The first element's data word is the second list element.
 * That element's payload stays.
 */
static void alias2_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[40];
	int rc;

	memset(b, 0xa5, sizeof b);
	put_word(b, lp(0, 6, 2));
	put_word(b + 8, sp(0, 1, 0));
	put_word(b + 16, sp(0, 1, 0));
	put_word(b + 24, 0x43);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || get_word(b) || get_word(b + 8) || get_word(b + 16) ||
	    get_word(b + 24) != 0x43 ||
	    get_word(b + 32) != 0xa5a5a5a5a5a5a5a5ull)
		bad("alias2");
	capn_free(&c);
}

/* Double-far pad of one word.
 * That word names a missing segment.
 * The bytes stay and the clear returns -1.
 */
static void dfar_short_row(const char *name, uint64_t pad)
{
	struct capn c;
	struct capn_segment seg;
	char b[16];
	int rc;

	memset(b, 0, sizeof b);
	put_word(b, fp(0, 8, 1));
	put_word(b + 8, pad);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != -1 || get_word(b) != fp(0, 8, 1) || get_word(b + 8) != pad)
		bad(name);
	capn_free(&c);
}

/* One intermediate one-pointer struct, then one data word.
 * The clear stays on the copy stacks.
 */
static void wide3_row(void)
{
	static const int ns[] = {8, 31, 32, 40};
	char name[16];
	int t;

	for (t = 0; t < 4; t++) {
		struct capn c;
		capn_ptr r, s, leaf[40];
		int i, n, rc;

		n = ns[t];
		snprintf(name, sizeof name, "wide3-%d", n);
		capn_init_malloc(&c);
		r = capn_root(&c);
		s = capn_new_struct(r.seg, 0, n);
		if (!s.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		for (i = 0; i < n; i++) {
			capn_ptr mid = capn_new_struct(r.seg, 0, 1);

			leaf[i] = capn_new_struct(r.seg, 8, 0);
			if (!mid.data || !leaf[i].data) {
				bad(name);
				capn_free(&c);
				return;
			}
			memset(leaf[i].data, 0xa5, 8);
			capn_setp(mid, 0, leaf[i]);
			capn_setp(s, i, mid);
		}
		capn_setp(r, 0, s);
#if !ZERO_ASAN
		if (!under_vg()) {
			malloc_calls = 0;
			malloc_bytes = 0;
			malloc_fail = 0;
			malloc_arm = 1;
		}
#endif
		rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
		malloc_arm = 0;
		if (!under_vg() && (rc || malloc_calls != 2 ||
				    malloc_bytes != 6336))
			bad(name);
		else if (under_vg() && rc)
			bad(name);
#else
		if (rc)
			bad(name);
#endif
		for (i = 0; i < n; i++) {
			if (!leaf[i].data || leaf[i].data[0])
				bad(name);
		}
		capn_free(&c);
	}
}

static size_t snap_len(struct capn *c)
{
	struct capn_segment *sg;
	size_t n = 0;

	for (sg = c->seglist; sg; sg = sg->next)
		n += sg->len;
	return n;
}

static int snap_fill(struct capn *c, char *p, size_t n)
{
	struct capn_segment *sg;
	size_t off = 0;

	for (sg = c->seglist; sg; sg = sg->next) {
		if (off + sg->len > n)
			return -1;
		memcpy(p + off, sg->data, sg->len);
		off += sg->len;
	}
	return off == n ? 0 : -1;
}

static int snap_same(struct capn *c, const char *p, size_t n)
{
	struct capn_segment *sg;
	size_t off = 0;

	for (sg = c->seglist; sg; sg = sg->next) {
		if (off + sg->len > n || memcmp(p + off, sg->data, sg->len))
			return 0;
		off += sg->len;
	}
	return off == n;
}

/* Fail the Nth malloc for every N a successful clear allocates.
 * The marked byte is zero after that success.
 * A failed malloc leaves every segment byte as it was.
 */
static void fault_one(const char *name,
		int (*build)(struct capn *, unsigned char **))
{
	struct capn c;
	unsigned char *mark;
	char *snap;
	size_t nb;
	int rc, m, i;

	memset(&c, 0, sizeof c);
	mark = NULL;
	if (build(&c, &mark) || !mark) {
		bad(name);
		capn_free(&c);
		return;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	m = under_vg() ? 0 : malloc_calls;
#else
	m = 0;
#endif
	if (rc || *mark)
		bad(name);
	capn_free(&c);
#if !ZERO_ASAN
	if (under_vg())
		return;
	for (i = 1; i <= m; i++) {
		memset(&c, 0, sizeof c);
		mark = NULL;
		if (build(&c, &mark)) {
			bad(name);
			capn_free(&c);
			return;
		}
		nb = snap_len(&c);
		snap = (char *) malloc(nb ? nb : 1);
		if (!snap || snap_fill(&c, snap, nb)) {
			bad(name);
			free(snap);
			capn_free(&c);
			return;
		}
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_limit = i - 1;
		malloc_fail = 1;
		malloc_arm = 1;
		rc = capn_setp(capn_root(&c), 0, nul());
		malloc_arm = 0;
		malloc_fail = 0;
		if (rc != -1 || !snap_same(&c, snap, nb))
			bad(name);
		free(snap);
		capn_free(&c);
	}
#else
	(void) snap;
	(void) nb;
	(void) m;
	(void) i;
#endif
}

/* Outer element 0 is an 8-byte struct.
 * Element 1 is a chain of one-element pointer lists, forty lists in all.
 */
static int build_deep40(struct capn *c, unsigned char **mark)
{
	capn_ptr r, top, cur, leaf;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	top = capn_new_ptr_list(r.seg, 2);
	leaf = capn_new_struct(r.seg, 8, 0);
	if (!top.data || !leaf.data)
		return -1;
	memset(leaf.data, 0xa5, 8);
	*mark = (unsigned char *) leaf.data;
	capn_setp(top, 0, leaf);
	cur = top;
	for (i = 0; i < 39; i++) {
		capn_ptr nxt = capn_new_ptr_list(r.seg, 1);

		if (!nxt.data)
			return -1;
		capn_setp(cur, i == 0 ? 1 : 0, nxt);
		cur = nxt;
	}
	capn_setp(r, 0, top);
	return 0;
}

static int build_wide3(struct capn *c, unsigned char **mark)
{
	capn_ptr r, s;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	s = capn_new_struct(r.seg, 0, 40);
	if (!s.data)
		return -1;
	for (i = 0; i < 40; i++) {
		capn_ptr mid = capn_new_struct(r.seg, 0, 1);
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (!mid.data || !leaf.data)
			return -1;
		memset(leaf.data, 0xa5, 8);
		if (i == 0)
			*mark = (unsigned char *) leaf.data;
		capn_setp(mid, 0, leaf);
		capn_setp(s, i, mid);
	}
	capn_setp(r, 0, s);
	return 0;
}

struct twblk {
	struct capn_segment seg;
	char data[];
};

static int build_twop(struct capn *c, unsigned char **mark, int n)
{
	int words = 3 * (n - 1) + 2;
	size_t bytes = (size_t) (words + 1) * 8u;
	struct twblk *blk;

	capn_init_malloc(c);
	blk = (struct twblk *) malloc(sizeof(*blk) + bytes);
	if (!blk)
		return -1;
	memset(blk, 0, sizeof(*blk) + bytes);
	memset(blk->data, 0x5a, bytes);
	twop_fill(blk->data, n);
	blk->seg.data = blk->data;
	blk->seg.len = (size_t) words * 8u;
	blk->seg.cap = bytes;
	blk->seg.user = blk;
	capn_append_segment(c, &blk->seg);
	*mark = (unsigned char *) (blk->data + (size_t) (words - 1) * 8u);
	return 0;
}

static int build_twop1000(struct capn *c, unsigned char **mark)
{
	return build_twop(c, mark, 1000);
}

/* Nine-pointer structs.
 * Slot 0 is an 8-byte leaf.
 * Slot 1 is the next struct.
 * Seventy structs are linked through slot 1.
 */
static int build_p9(struct capn *c, unsigned char **mark)
{
	capn_ptr r, s;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	s = capn_new_struct(r.seg, 0, 9);
	if (!s.data || capn_setp(r, 0, s))
		return -1;
	for (i = 0; i < 70; i++) {
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);
		capn_ptr nxt = nul();

		if (i + 1 < 70)
			nxt = capn_new_struct(s.seg, 0, 9);
		if (!leaf.data || (i + 1 < 70 && !nxt.data))
			return -1;
		memset(leaf.data, 0x5a, 8);
		if (i == 0)
			*mark = (unsigned char *) leaf.data;
		if (capn_setp(s, 0, leaf))
			return -1;
		if (i + 1 < 70) {
			if (capn_setp(s, 1, nxt))
				return -1;
			s = nxt;
		}
	}
	return 0;
}

/* Leaf in slot 0, the next list in slot 1. */
static int build_plleaf(struct capn *c, unsigned char **mark)
{
	capn_ptr r, top;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	top = capn_new_ptr_list(r.seg, 2);
	if (!top.data || capn_setp(r, 0, top))
		return -1;
	for (i = 0; i < 70; i++) {
		capn_ptr leaf = capn_new_struct(top.seg, 8, 0);
		capn_ptr nxt = nul();

		if (!leaf.data)
			return -1;
		memset(leaf.data, 0x5a, 8);
		if (i == 0)
			*mark = (unsigned char *) leaf.data;
		if (capn_setp(top, 0, leaf))
			return -1;
		if (i + 1 < 70) {
			nxt = capn_new_ptr_list(top.seg, 2);
			if (!nxt.data || capn_setp(top, 1, nxt))
				return -1;
			top = nxt;
		}
	}
	return 0;
}

/* The clear stays on the two copy stacks. */
static void twop_heap(int n, const char *name)
{
	struct capn c;
	unsigned char *mark = NULL;
	int words = 3 * (n - 1) + 2;
	int rc;

	memset(&c, 0, sizeof c);
	if (build_twop(&c, &mark, n) || !mark) {
		bad(name);
		capn_free(&c);
		return;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (rc || malloc_calls != 2 || malloc_bytes != 6336))
		bad(name);
	else if (under_vg() && rc)
		bad(name);
#else
	if (rc)
		bad(name);
#endif
	if (!twop_clear(c.seglist->data, words))
		bad(name);
	capn_free(&c);
}

/* depth is the number of one-pointer structs before the data word. */
static void fan_row(int depth, int n, const char *name)
{
	struct capn c;
	capn_ptr r, s, leaf[64];
	int i, k, rc;

	if (n > 64) {
		bad(name);
		return;
	}
	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, n);
	if (!s.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr cur = s;
		int slot = i;

		for (k = 0; k < depth; k++) {
			capn_ptr mid = capn_new_struct(r.seg, 0, 1);

			if (!mid.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			capn_setp(cur, slot, mid);
			cur = mid;
			slot = 0;
		}
		leaf[i] = capn_new_struct(r.seg, 8, 0);
		if (!leaf[i].data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf[i].data, 0xa5, 8);
		capn_setp(cur, 0, leaf[i]);
	}
	capn_setp(r, 0, s);
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (rc || malloc_calls != 2 || malloc_bytes != 6336))
		bad(name);
	else if (under_vg() && rc)
		bad(name);
#else
	if (rc)
		bad(name);
#endif
	for (i = 0; i < n; i++) {
		if (!leaf[i].data || leaf[i].data[0])
			bad(name);
	}
	capn_free(&c);
}

static void fill_dfar24(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, 0x0000000100000000ull);
	put_word(p + 16, 0x0000000100000000ull);
}

static void fill_dfar24a5(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, 0xa5a5a5a5a5a5a5a5ull);
	put_word(p + 16, 0xa5a5a5a5a5a5a5a5ull);
}

static void fill_dfar32(char *p)
{
	put_word(p, fp(0, 8, 1));
	put_word(p + 8, 0x0000000100000000ull);
	put_word(p + 16, 0x2222);
	put_word(p + 24, 0x3333);
}

static void fill_other(char *p)
{
	put_word(p, sp(0, 2, 1));
	put_word(p + 8, 0x1111);
	put_word(p + 16, 0x1fffffffcull);
	put_word(p + 24, 0x43);
}

static void fill_other_list(char *p)
{
	put_word(p, lp(0, 6, 1));
	put_word(p + 8, 0x43);
}

static void fill_other_far(char *p)
{
	put_word(p, fp(0, 8, 0));
	put_word(p + 8, 0x43);
}

static int chain_bytes(struct capn *c);
static int count_byte(struct capn *c, unsigned char v)
{
	struct capn_segment *s;
	size_t i;
	int n = 0;

	for (s = c->seglist; s; s = s->next) {
		for (i = 0; i < s->len; i++) {
			if ((unsigned char) s->data[i] == v)
				n++;
		}
	}
	return n;
}

static void words_row(const char *name, const uint64_t *in, const uint64_t *exp,
		int words, int want)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	int i, rc;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	for (i = 0; i < words; i++)
		put_word(b + (size_t) i * 8u, in[i]);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != want || !isa(b + words * 8, 8, 0x5a))
		bad(name);
	for (i = 0; i < words; i++) {
		if (get_word(b + (size_t) i * 8u) != exp[i])
			bad(name);
	}
	capn_free(&c);
	free(b);
}

static void kind_rows(void)
{
	const uint64_t a5 = 0xa5a5a5a5a5a5a5a5ull;
	const uint64_t b6 = 0xb6b6b6b6b6b6b6b6ull;
	const uint64_t c7 = 0xc7c7c7c7c7c7c7c7ull;
	const uint64_t d8 = 0xd8d8d8d8d8d8d8d8ull;
	const uint64_t tag = 0x0000000100000000ull;
	uint64_t in[7], exp[7];
	int k;

	for (k = 0; k < 4; k++) {
		char name[16];

		in[0] = fp(0, 8, 1);
		in[1] = 0x20u + (uint64_t) k;
		in[2] = tag;
		in[3] = 0x11;
		in[4] = a5;
		in[5] = b6;
		sprintf(name, "kind%d", k);
		if (k == 2) {
			exp[0] = exp[1] = exp[2] = exp[4] = 0;
			exp[3] = 0x11;
			exp[5] = b6;
			words_row(name, in, exp, 6, 0);
		} else {
			words_row(name, in, in, 6, -1);
		}
	}
	in[0] = fp(0, 8, 1);
	in[1] = 0x20;
	words_row("kind0-16", in, in, 2, -1);
	in[0] = fp(0, 8, 1);
	in[1] = 0x43;
	in[2] = tag;
	words_row("pad43-24", in, in, 3, -1);
	in[3] = a5;
	words_row("pad43", in, in, 4, -1);
	{
		uint64_t n[9], e[9];
		int i;

		n[0] = sp(0, 0, 2);
		n[1] = sp(6, 1, 0);
		n[2] = fp(0, 8, 1);
		n[3] = 0x20;
		n[4] = tag;
		n[5] = 0x11;
		n[6] = b6;
		n[7] = c7;
		n[8] = a5;
		for (i = 0; i < 9; i++)
			e[i] = n[i];
		words_row("nest-kind0", n, e, 9, -1);
		n[0] = lp(0, 6, 2);
		e[0] = n[0];
		words_row("list-kind0", n, e, 9, -1);
		n[0] = fp(0, 8, 0);
		n[1] = fp(0, 8, 1);
		n[2] = 0x20;
		n[3] = tag;
		e[0] = e[1] = e[2] = 0;
		e[3] = tag;
		words_row("sfar-kind0", n, e, 4, 0);
	}
	in[0] = sp(0, 0, 2);
	in[1] = sp(1, 1, 0);
	in[2] = 0x43;
	in[3] = a5;
	in[4] = b6;
	in[5] = c7;
	in[6] = d8;
	words_row("part43", in, in, 7, -1);
}

static void heap_arm(void)
{
#if !ZERO_ASAN
	if (under_vg())
		return;
	malloc_calls = 0;
	malloc_bytes = 0;
	malloc_fail = 0;
	malloc_arm = 1;
#else
	(void) 0;
#endif
}

static void heap_check(const char *name, int rc)
{
#if !ZERO_ASAN
	malloc_arm = 0;
	if (under_vg()) {
		if (rc)
			bad(name);
		return;
	}
	if (rc || malloc_calls != 2 || malloc_bytes != 6336)
		bad(name);
#else
	if (rc)
		bad(name);
#endif
}

/* depth is the number of one-pointer structs before the data word.
 * gap places an 8-byte struct between the parent and the children.
 * fill places a large struct first.
 * Later objects then sit in later segments.
 */
static void fan_shape(int depth, int n, int gap, int fill, const char *name)
{
	struct capn c;
	capn_ptr r, s, gap_p;
	int i, k, rc;
	int gap_n = 0, fill_n = 0;

	capn_init_malloc(&c);
	r = capn_root(&c);
	if (fill) {
		capn_ptr big = capn_new_struct(r.seg, 3500, 0);

		if (!big.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(big.data, 0x11, 3500);
		fill_n = 3500;
	}
	s = capn_new_struct(r.seg, 0, n);
	if (gap) {
		gap_p = capn_new_struct(r.seg, 8, 0);
		if (!gap_p.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(gap_p.data, 0x5a, 8);
		gap_n = 8;
	}
	if (!s.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr cur = s;
		int slot = i;

		for (k = 0; k < depth; k++) {
			capn_ptr mid = capn_new_struct(r.seg, 0, 1);

			if (!mid.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			capn_setp(cur, slot, mid);
			cur = mid;
			slot = 0;
		}
		{
			capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

			if (!leaf.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			memset(leaf.data, 0xa5, 8);
			capn_setp(cur, 0, leaf);
		}
	}
	capn_setp(r, 0, s);
	heap_arm();
	rc = capn_setp(r, 0, nul());
	heap_check(name, rc);
	if (count_byte(&c, 0xa5) || count_byte(&c, 0x5a) != gap_n ||
	    (fill && count_byte(&c, 0x11) != fill_n))
		bad(name);
	capn_free(&c);
}

static void twop_fan(int n, int len, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	int i, k, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, n);
	if (!s.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr cur = s;
		int slot = i;

		for (k = 0; k < len; k++) {
			capn_ptr mid = capn_new_struct(cur.seg ? cur.seg : r.seg, 0, 2);

			if (!mid.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			capn_setp(cur, slot, mid);
			cur = mid;
			slot = 0;
		}
	}
	capn_setp(r, 0, s);
	heap_arm();
	rc = capn_setp(r, 0, nul());
	heap_check(name, rc);
	if (chain_bytes(&c))
		bad(name);
	capn_free(&c);
}

struct race_box {
	int bad;
};

/* Forty nested 2-element pointer lists.
 * Element 0 is the next list.
 * Element 1 is an 8-byte struct.
 * Each thread uses its own message.
 */
static void *race_lists(void *arg)
{
	struct race_box *b = arg;
	int n;

	for (n = 0; n < 200; n++) {
		struct capn c;
		capn_ptr r, cur;
		int i, rc;

		capn_init_malloc(&c);
		r = capn_root(&c);
		cur = r;
		for (i = 0; i < 40; i++) {
			capn_ptr list, leaf;

			list = capn_new_ptr_list(cur.seg ? cur.seg : r.seg, 2);
			if (!list.data) {
				b->bad++;
				capn_free(&c);
				return NULL;
			}
			leaf = capn_new_struct(list.seg, 8, 0);
			if (!leaf.data) {
				b->bad++;
				capn_free(&c);
				return NULL;
			}
			memset(leaf.data, 0xa5, 8);
			if (capn_setp(list, 1, leaf) || capn_setp(cur, 0, list)) {
				b->bad++;
				capn_free(&c);
				return NULL;
			}
			cur = list;
		}
		rc = capn_setp(r, 0, nul());
		if (rc || count_byte(&c, 0xa5))
			b->bad++;
		capn_free(&c);
	}
	return NULL;
}

static int chain_bytes(struct capn *c)
{
	struct capn_segment *s;
	size_t i;

	for (s = c->seglist; s; s = s->next) {
		for (i = 0; i < s->len; i++) {
			if ((unsigned char) s->data[i])
				return 1;
		}
	}
	return 0;
}

static void *race_far(void *arg)
{
	struct race_box *b = arg;
	struct capn c;
	capn_ptr r, cur, leaf;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	cur = r;
	for (i = 0; i < 2000; i++) {
		capn_ptr nxt = capn_new_struct(cur.seg ? cur.seg : r.seg, 0, 1);

		if (!nxt.data && !nxt.seg) {
			b->bad++;
			capn_free(&c);
			return NULL;
		}
		if (capn_setp(cur, 0, nxt)) {
			b->bad++;
			capn_free(&c);
			return NULL;
		}
		cur = nxt;
	}
	leaf = capn_new_struct(cur.seg ? cur.seg : r.seg, 8, 0);
	if (!leaf.data) {
		b->bad++;
		capn_free(&c);
		return NULL;
	}
	memset(leaf.data, 0xa5, 8);
	rc = capn_setp(cur, 0, leaf);
	rc |= capn_setp(r, 0, nul());
	if (rc || chain_bytes(&c))
		b->bad++;
	capn_free(&c);
	return NULL;
}

static void race_rows(void)
{
	pthread_t th[8];
	struct race_box box[8];
	int i;

	for (i = 0; i < 8; i++) {
		box[i].bad = 0;
		if (pthread_create(&th[i], NULL, race_lists, &box[i])) {
			bad("racenest");
			return;
		}
	}
	for (i = 0; i < 8; i++) {
		pthread_join(th[i], NULL);
		if (box[i].bad)
			bad("racenest");
	}
	for (i = 0; i < 2; i++) {
		box[i].bad = 0;
		if (pthread_create(&th[i], NULL, race_far, &box[i])) {
			bad("racefar");
			return;
		}
	}
	for (i = 0; i < 2; i++) {
		pthread_join(th[i], NULL);
		if (box[i].bad)
			bad("racefar");
	}
}

static void s33_rows(void)
{
	int d, n;

	kind_rows();
	for (d = 2; d <= 4; d++) {
		for (n = 40; n <= 100; n += n == 40 ? 24 : 36) {
			char name[32];

			if (!(d == 2 && n < 100) && !(d == 3 && n < 100)) {
				sprintf(name, "fanp-%d-%d", d + 1, n);
				fan_shape(d, n, 0, 0, name);
			}
			sprintf(name, "fang-%d-%d", d + 1, n);
			fan_shape(d, n, 1, 0, name);
			sprintf(name, "fanm-%d-%d", d + 1, n);
			fan_shape(d, n, 0, 1, name);
		}
	}
	twop_fan(40, 4, "twfan-40-4");
	twop_fan(64, 8, "twfan-64-8");
	twop_fan(100, 16, "twfan-100-16");
	race_rows();
}

static void s32_rows(void)
{
	twop_heap(34, "twop-34");
	twop_heap(64, "twop-64");
	twop_heap(1000, "twop-1000");
	twop_heap(10000, "twop-10000");
	fan_row(2, 40, "fan3-40");
	fan_row(2, 64, "fan3-64");
	fan_row(3, 40, "fan4-40");
	fan_row(3, 64, "fan4-64");
	same_row("dfar24", fill_dfar24, 3);
	same_row("dfar24a5", fill_dfar24a5, 3);
	same_row("dfar32", fill_dfar32, 4);
	same_row("other", fill_other, 4);
	same_row("other-list", fill_other_list, 2);
	same_row("other-far", fill_other_far, 2);
	fault_one("deep40", build_deep40);
	fault_one("wide3f", build_wide3);
	fault_one("twopf", build_twop1000);
	fault_one("p9f", build_p9);
	fault_one("plleaf", build_plleaf);
}

static void s31_rows(void)
{
	preptr_row();
	pre4_row();
	alias2_row();
	dfar_short_row("dfar-miss", 0x100000000ull);
	dfar_short_row("dfar-a5", 0xa5a5a5a5a5a5a5a5ull);
	wide3_row();
	twop_row(20, "twop20", 5);
	twop_row(33, "twop33", 8);
	twop_row(64, "twop64", 15);
	twop_row(1000, "twop1000", 80);
}

static void s29_rows(void)
{
	twop_row(2, "twop2", 0);
	twop_row(3, "twop3", 0);
	twop_row(4, "twop4", 0);
	twop_row(8, "twop8", 0);
	image_row("nest56", fill_nest56, 7, NULL, 0);
	missseg_row();
	same_row("missfar", fill_missfar, 1);
	list40_row();
	off1_row(8, "off1-8");
	spine_long(2, "spine2w");
	p3_row(2, "p3-2");
	farself_row();
	farpad_row("farcyc", 6, fp(0, 16, 0), fp(0, 32, 0), fp(0, 16, 0), 1);
	btree_row();
	preseg_row("prestruct", 0x00000004fffffff8ull);
	preseg_row("prelist", 0x00000025fffffff9ull);
	depth40_row();
}

static void s28_rows(void)
{
	static const int ov_live[] = {4, 5, 6};
	static const int w10_live[] = {6, 9};

	image_row("ov8", fill_ov8, 8, ov_live, 3);
	image_row("sp16", fill_sp16, 16, NULL, 0);
	image_row("w10", fill_w10, 10, w10_live, 2);
	image_row("null2", fill_null2, 4, NULL, 0);
	cycle_row("cycB", fill_cyc, 32);
	cycle_zero_row("cycA", fill_cyca, 32);
	cycle_row("plcyc", fill_plcyc, 16);
	grow_slot_row();
}

static void s27_rows(void)
{
	static const struct zr rev2_z[] = {{0, 18}, {30, 39}, {50, 50}};
	static const struct zr simple_z[] = {{0, 9}, {20, 20}};
	static const struct zr dfar_z[] = {{0, 11}, {20, 20}};
	static const struct zr neg_z[] = {{0, 13}};
	static const struct keep spine2_k[] = {
		{1, 0x0002000000000004ull},
		{5, 0x0000000100000000ull},
		{6, 0xa5a5a5a5a5a5a5a5ull},
		{7, 0xa5a5a5a5a5a5a5a5ull}
	};
	static const int wide[] = {65, 80, 96};
	int i;

	for (i = 0; i < 3; i++) {
		char n[24];

		sprintf(n, "rev2-%d", wide[i]);
		range_row(n, fill_rev2wide, wide[i], rev2_z, 3);
		sprintf(n, "simple-%d", wide[i]);
		range_row(n, fill_simplewide, wide[i], simple_z, 2);
		sprintf(n, "dfar-%d", wide[i]);
		range_row(n, fill_dfarwide, wide[i], dfar_z, 2);
		sprintf(n, "neg-%d", wide[i]);
		range_row(n, fill_negwide, wide[i], neg_z, 1);
	}
	image_fail("cycle80", fill_cycle80, 80);
	comp29_row();
	keep_row("spine2", fill_spine2, 8, spine2_k, 4);
	spine_zero(2, "spz2");
	spine_zero(8, "spz8");
	spine_zero(16, "spz16");
	spine_zero(31, "spz31");
	spine_zero(32, "spz32");
}

static void abi_row(void)
{
	union {
		struct capn obj;
		unsigned char raw[160];
	} box;
	struct capn *c;
	capn_ptr r, s;
	int rc;

	if (sizeof(struct capn) != 128)
		bad("abi-size");
	memset(box.raw, 0xa5, sizeof box.raw);
	c = &box.obj;
	capn_init_malloc(c);
	if (box.raw[128] != 0xa5 || box.raw[135] != 0xa5) {
		bad("abi-canary");
		capn_free(c);
		return;
	}
	r = capn_root(c);
	s = capn_new_struct(r.seg, 8, 0);
	if (!s.data) {
		bad("abi-alloc");
		capn_free(c);
		return;
	}
	memset(s.data, 0xa5, 8);
	rc = capn_setp(r, 0, s);
	rc |= capn_setp(r, 0, nul());
	if (rc || count_byte(c, 0xa5))
		bad("abi-clear");
	capn_free(c);
}

static void s34_rows(void)
{
	const uint64_t a5 = 0xa5a5a5a5a5a5a5a5ull;
	const uint64_t b6 = 0xb6b6b6b6b6b6b6b6ull;
	const uint64_t tag = 0x0000000100000000ull;
	uint64_t in[8], exp[8];

	in[0] = sp(0, 0, 2);
	in[1] = sp(2, 0, 1);
	in[2] = sp(3, 0, 1);
	in[3] = tag;
	in[4] = sp(1, 1, 0);
	in[5] = a5;
	in[6] = b6;
	exp[0] = exp[1] = exp[2] = exp[4] = exp[6] = 0;
	exp[3] = tag;
	exp[5] = a5;
	words_row("fansmall", in, exp, 7, 0);

	in[0] = 3;
	words_row("cap0", in, in, 1, -1);
	in[0] = 0x100000003ull;
	words_row("capidx", in, in, 1, -1);
	in[0] = fp(0, 8, 1);
	in[1] = 0x1a;
	in[2] = 0x100000003ull;
	in[3] = 0;
	words_row("captag", in, in, 4, -1);
	in[0] = 0xf00000001ull;
	in[1] = a5;
	words_row("compbad", in, in, 2, -1);
	in[0] = sp(0, 0, 2);
	in[1] = sp(1, 1, 0);
	in[2] = 3;
	in[3] = a5;
	words_row("cap-struct", in, in, 4, -1);
	in[0] = lp(0, 6, 2);
	in[1] = sp(1, 1, 0);
	in[2] = 3;
	in[3] = a5;
	words_row("cap-list", in, in, 4, -1);
	in[0] = fp(0, 8, 0);
	in[1] = 3;
	words_row("cap-far", in, in, 2, -1);
	in[0] = 0x43;
	words_row("other0", in, in, 1, -1);
	in[0] = fp(0, 8, 1);
	in[1] = 0x1a;
	in[2] = 0x43;
	in[3] = 0;
	words_row("other-dfar", in, in, 4, -1);
	in[0] = fp(0, 8, 1);
	in[1] = 0x1a;
	in[2] = 2;
	in[3] = a5;
	words_row("fartag", in, in, 4, -1);
	in[0] = fp(0, 8, 0);
	in[1] = 0xf00000001ull;
	in[2] = a5;
	words_row("comp-far", in, in, 3, -1);
	in[0] = fp(0, 8, 1);
	in[1] = 0x22;
	in[2] = 0xf00000001ull;
	in[3] = 0;
	in[4] = a5;
	words_row("comp-dfar", in, in, 5, -1);
	in[0] = 0xf00000001ull;
	in[1] = 2;
	words_row("comp-far-tag", in, in, 2, -1);
	in[0] = 0xf00000001ull;
	in[1] = 0x43;
	words_row("comp-other-tag", in, in, 2, -1);
	in[0] = 0xf00000001ull;
	in[1] = 3;
	words_row("comp-cap-tag", in, in, 2, -1);
	in[0] = sp(0, 0, 1);
	in[1] = 3;
	words_row("cap-slot", in, in, 2, -1);
	in[0] = lp(0, 6, 1);
	in[1] = 3;
	words_row("cap-list1", in, in, 2, -1);
	in[0] = lp(0, 6, 1);
	in[1] = 0x43;
	words_row("other-list1", in, in, 2, -1);
	in[0] = sp(0, 0, 2);
	in[1] = sp(2, 1, 0);
	in[2] = lp(2, 7, 1);
	in[3] = 0x11;
	in[4] = a5;
	in[5] = b6;
	{
		uint64_t exp[6];
		int ei;

		for (ei = 0; ei < 6; ei++)
			exp[ei] = in[ei];
		words_row("comp-struct", in, exp, 6, -1);
	}
	abi_row();
}

static void prefix_rows(void)
{
	static const int keep3[] = {1, 2, 3};
	static const int keep1[] = {1};
	uint64_t pin[3], pex[3];

	image_row("dfar-short", fill_dfar_short, 2, NULL, 0);
	image_row("list10", fill_list10, 4, keep3, 3);
	image_row("byte100", fill_byte100, 4, keep3, 3);
	image_row("raw82", fill_raw82, 2, keep1, 1);
	image_row("byte9", fill_byte9, 2, keep1, 1);
	image_row("bit80", fill_bit80, 2, keep1, 1);
	image_row("two8", fill_two8, 2, keep1, 1);
	image_row("four6", fill_four6, 2, keep1, 1);
	image_row("eight4", fill_eight4, 2, keep1, 1);
	pin[0] = lp(0, 6, 4);
	pin[1] = sp(0, 1, 0);
	pin[2] = 0xa5a5a5a5a5a5a5a5ull;
	pex[0] = 0;
	pex[1] = pin[1];
	pex[2] = pin[2];
	words_row("ptr4", pin, pex, 3, 0);
	image_row("dfar-list", fill_dfar_list, 4, NULL, 0);
	image_row("sfar-oob", fill_sfar, 2, NULL, 0);
	back_edge_row();
	grow_fail_row();
	list_frame_row();
	order_rows();
	grow_d31_row();
	depth20_row();
	heap_one("heap-struct8", 0);
	heap_one("heap-spine", 1);
	s26_rows();
	s27_rows();
	s28_rows();
	s29_rows();
	s31_rows();
	s32_rows();
	s33_rows();
	s34_rows();
}

static size_t seg_nonzero(struct capn *c, size_t *len)
{
	struct capn_segment *s;
	size_t n = 0, L = 0, i;

	for (s = c->seglist; s; s = s->next) {
		L += s->len;
		for (i = 0; i < s->len; i++) {
			if (s->data[i])
				n++;
		}
	}
	if (len)
		*len = L;
	return n;
}

static void expect_zero(const char *name, struct capn *c, capn_ptr r)
{
	size_t len = 0, nz;
	int rc = capn_setp(r, 0, nul());

	nz = seg_nonzero(c, &len);
	if (rc || nz)
		bad(name);
	capn_free(c);
}

static void side_chain(int n, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	int i;
	size_t len = 0, nz;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr mid = capn_new_struct(s.seg, 0, 1);
		capn_ptr leaf = capn_new_struct(s.seg, 8, 0);
		capn_ptr nxt = nul();

		if (i + 1 < n)
			nxt = capn_new_struct(s.seg, 0, 2);
		if (!mid.data || !leaf.data || (i + 1 < n && !nxt.data)) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		if (capn_setp(mid, 0, leaf) || capn_setp(s, 1, mid)) {
			bad(name);
			capn_free(&c);
			return;
		}
		if (i + 1 < n) {
			if (capn_setp(s, 0, nxt)) {
				bad(name);
				capn_free(&c);
				return;
			}
			s = nxt;
		}
	}
	if (n == 67) {
		nz = seg_nonzero(&c, &len);
		if (len != 2152 || nz != 803)
			bad(name);
	}
	expect_zero(name, &c, r);
}

static void p5_chain(int n, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 5);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_struct(s.seg, 0, 5);

		if (!nxt.data || capn_setp(s, 0, nxt)) {
			bad(name);
			capn_free(&c);
			return;
		}
		s = nxt;
	}
	expect_zero(name, &c, r);
}

static void fan_depth(int depth, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	int i, k;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 2);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < 2; i++) {
		capn_ptr cur = s;
		int slot = i;

		for (k = 0; k < depth; k++) {
			capn_ptr mid = capn_new_struct(r.seg, 0, 1);

			if (!mid.data || capn_setp(cur, slot, mid)) {
				bad(name);
				capn_free(&c);
				return;
			}
			cur = mid;
			slot = 0;
		}
		{
			capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

			if (!leaf.data) {
				bad(name);
				capn_free(&c);
				return;
			}
			memset(leaf.data, 0xa5, 8);
			if (capn_setp(cur, 0, leaf)) {
				bad(name);
				capn_free(&c);
				return;
			}
		}
	}
	{
		struct capn_segment *sg;
		size_t nz = 0;
		int wild = 0;
		int rc = capn_setp(r, 0, nul());

		if (rc) {
			bad(name);
			capn_free(&c);
			return;
		}
		for (sg = c.seglist; sg; sg = sg->next) {
			size_t i;

			for (i = 0; i + 8 <= sg->len; i += 8) {
				uint64_t w = get_word(sg->data + i);

				if (!w)
					continue;
				if (w == 0x0001000000000000ull ||
				    w == 0x0000000100000000ull)
					nz += 1;
				else
					wild = 1;
			}
			if ((sg->len & 7) != 0) {
				size_t i;

				for (i = sg->len & ~(size_t) 7; i < sg->len; i++) {
					if (sg->data[i])
						wild = 1;
				}
			}
		}
		/* Later segments keep one landing word per packed struct.
		 * Depth 1000 leaves 1496 of them.
		 * Depth 4000 leaves 7472 of them.
		 * Both match the reference clear. */
		if (wild || (depth == 1000 && nz != 1496) ||
		    (depth == 4000 && nz != 7472) ||
		    (depth != 1000 && depth != 4000 && nz != 0))
			bad(name);
		capn_free(&c);
	}
}

static void wide_chain(int n, const char *name)
{
	struct capn c;
	capn_ptr r, s;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	s = capn_new_struct(r.seg, 0, 3);
	if (!s.data || capn_setp(r, 0, s)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr a = capn_new_struct(s.seg, 8, 0);
		capn_ptr b = capn_new_struct(s.seg, 8, 0);
		capn_ptr nxt = nul();

		if (i + 1 < n)
			nxt = capn_new_struct(s.seg, 0, 3);
		if (!a.data || !b.data || (i + 1 < n && !nxt.data)) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(a.data, 0xa5, 8);
		memset(b.data, 0xa5, 8);
		if (capn_setp(s, 1, a) || capn_setp(s, 2, b)) {
			bad(name);
			capn_free(&c);
			return;
		}
		if (i + 1 < n) {
			if (capn_setp(s, 0, nxt)) {
				bad(name);
				capn_free(&c);
				return;
			}
			s = nxt;
		}
	}
	expect_zero(name, &c, r);
}

static void plist_chain(int n, const char *name)
{
	struct capn c;
	capn_ptr r, cur, leaf;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	cur = capn_new_ptr_list(r.seg, 1);
	if (!cur.data || capn_setp(r, 0, cur)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_ptr_list(r.seg, 1);

		if (!nxt.data || capn_setp(cur, 0, nxt)) {
			bad(name);
			capn_free(&c);
			return;
		}
		cur = nxt;
	}
	leaf = capn_new_struct(r.seg, 8, 0);
	if (!leaf.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	memset(leaf.data, 0xa5, 8);
	if (capn_setp(cur, 0, leaf)) {
		bad(name);
		capn_free(&c);
		return;
	}
	{
		struct capn_segment *sg;
		size_t nz = 0;
		int wild = 0;
		int rc = capn_setp(r, 0, nul());

		if (rc) {
			bad(name);
			capn_free(&c);
			return;
		}
		for (sg = c.seglist; sg; sg = sg->next) {
			size_t i;

			for (i = 0; i + 8 <= sg->len; i += 8) {
				uint64_t w = get_word(sg->data + i);

				if (!w)
					continue;
				nz += 2;
				if (w != 0x0000000e00000001ull)
					wild = 1;
			}
			if ((sg->len & 7) != 0) {
				size_t i;

				for (i = sg->len & ~(size_t) 7; i < sg->len; i++) {
					if (sg->data[i])
						wild = 1;
				}
			}
		}
		if (wild || (n == 1000 && nz != 996) ||
		    (n == 4000 && nz != 6972) ||
		    (n != 1000 && n != 4000 && nz != 0))
			bad(name);
		capn_free(&c);
	}
}

static void sil_chain(int n, const char *name)
{
	struct capn c;
	capn_ptr r, cur, leaf;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	cur = capn_new_struct_list(r.seg, 1, 0, 1);
	if (!cur.data || capn_setp(r, 0, cur)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr nxt = capn_new_struct_list(r.seg, 1, 0, 1);
		capn_ptr el = capn_getp(cur, 0, 0);

		if (!nxt.data || !el.data || capn_setp(el, 0, nxt)) {
			bad(name);
			capn_free(&c);
			return;
		}
		cur = nxt;
	}
	leaf = capn_new_struct(r.seg, 8, 0);
	{
		capn_ptr el = capn_getp(cur, 0, 0);

		if (!leaf.data || !el.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		if (capn_setp(el, 0, leaf)) {
			bad(name);
			capn_free(&c);
			return;
		}
	}
	{
		struct capn_segment *sg;
		size_t nz = 0;
		int wild = 0;
		int rc = capn_setp(r, 0, nul());

		if (rc) {
			bad(name);
			capn_free(&c);
			return;
		}
		for (sg = c.seglist; sg; sg = sg->next) {
			size_t i;

			for (i = 0; i + 8 <= sg->len; i += 8) {
				uint64_t w = get_word(sg->data + i);

				if (!w)
					continue;
				if (w == 0x0000000f00000001ull)
					nz += 2;
				else if (w == 0x0000000100000000ull)
					nz += 1;
				else
					wild = 1;
			}
			if ((sg->len & 7) != 0) {
				size_t i;

				for (i = sg->len & ~(size_t) 7; i < sg->len; i++) {
					if (sg->data[i])
						wild = 1;
				}
			}
		}
		if (wild || (n == 1000 && nz != 1491) ||
		    (n == 4000 && nz != 7455) ||
		    (n != 1000 && n != 4000 && nz != 0))
			bad(name);
		capn_free(&c);
	}
}

static int setp_segs(char **segs, const int *lens, int nseg)
{
	struct capn c;
	struct capn_segment seg[2];
	int i, rc;

	capn_init_malloc(&c);
	for (i = 0; i < nseg; i++) {
		memset(&seg[i], 0, sizeof seg[i]);
		seg[i].data = segs[i];
		seg[i].len = (size_t) lens[i];
		seg[i].cap = (size_t) lens[i];
		capn_append_segment(&c, &seg[i]);
	}
	rc = capn_setp(capn_root(&c), 0, nul());
	capn_free(&c);
	return rc;
}

static int words_clear(const char *b, int n, int skip)
{
	int i;

	for (i = 0; i < n; i++) {
		if (i == skip)
			continue;
		if (get_word(b + i * 8))
			return 0;
	}
	return 1;
}

static void near_row(int n, const char *name)
{
	char *b = (char *) malloc((size_t) (n + 1) * 8u);
	int i, rc;
	char *segs[1];
	int lens[1];

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (n + 1) * 8u);
	for (i = 0; i < n - 1; i++)
		put_word(b + i * 8, sp(0, 0, 1));
	put_word(b + (n - 1) * 8, sp(-n, 0, 1));
	segs[0] = b;
	lens[0] = n * 8;
	rc = setp_segs(segs, lens, 1);
	if (rc || !words_clear(b, n, -1) ||
	    get_word(b + n * 8) != 0x5a5a5a5a5a5a5a5aull)
		bad(name);
	free(b);
}

static void list_far_row(int count, const char *name)
{
	int words = 1 + count + 1;
	char *b = (char *) calloc((size_t) words, 8u);
	int i, rc;
	char *segs[1];
	int lens[1];

	if (!b) {
		bad(name);
		return;
	}
	put_word(b, lp(0, 6, count));
	put_word(b + 8, fp(0, 16, 0));
	put_word(b + 16, fp(0, 8, 0));
	for (i = 3; i <= count; i++)
		put_word(b + i * 8, 0);
	put_word(b + (1 + count) * 8, 0x5a5a5a5a5a5a5a5aull);
	segs[0] = b;
	lens[0] = words * 8;
	rc = setp_segs(segs, lens, 1);
	/* The element fars cycle, so both clears fault.
	 * No word changes.
	 */
	if (rc == 0 || get_word(b) != lp(0, 6, count) ||
	    get_word(b + 8) != fp(0, 16, 0) ||
	    get_word(b + 16) != fp(0, 8, 0) ||
	    get_word(b + (words - 1) * 8) != 0x5a5a5a5a5a5a5a5aull)
		bad(name);
	free(b);
}

static void comp_far_row(int el, const char *name)
{
	int body = 1 + el;
	int words = 1 + body + 2;
	char *b = (char *) calloc((size_t) words, 8u);
	int i, rc;
	char *segs[1];
	int lens[1];

	if (!b) {
		bad(name);
		return;
	}
	put_word(b, lp(0, 7, body));
	put_word(b + 8, sp(el, 0, 1));
	for (i = 0; i < el - 1; i++)
		put_word(b + (2 + i) * 8, 0);
	put_word(b + (1 + el) * 8, fp(0, (2 + el) * 8, 0));
	put_word(b + (2 + el) * 8, fp(0, (1 + el) * 8, 0));
	put_word(b + (3 + el) * 8, 0x5a5a5a5a5a5a5a5aull);
	segs[0] = b;
	lens[0] = words * 8;
	rc = setp_segs(segs, lens, 1);
	/* The last two element fars cycle.
	 * Both clears fault and the words stay.
	 */
	if (rc == 0 || get_word(b) != lp(0, 7, body) ||
	    get_word(b + 8) != sp(el, 0, 1) ||
	    get_word(b + (1 + el) * 8) != fp(0, (2 + el) * 8, 0) ||
	    get_word(b + (2 + el) * 8) != fp(0, (1 + el) * 8, 0) ||
	    get_word(b + (words - 1) * 8) != 0x5a5a5a5a5a5a5a5aull)
		bad(name);
	free(b);
}

static void spine_row2(int n, int twoseg, const char *name)
{
	char *b = (char *) calloc((size_t) n + 4u, 8u);
	char *b2 = twoseg ? (char *) calloc(2, 8u) : NULL;
	int i, rc;
	char *segs[2];
	int lens[2];

	if (!b || (twoseg && !b2)) {
		bad(name);
		free(b);
		free(b2);
		return;
	}
	for (i = 0; i < n - 1; i++)
		put_word(b + i * 8, sp(0, 0, 1));
	put_word(b + (n - 1) * 8, sp(0, 0, 1));
	if (!twoseg) {
		put_word(b + n * 8, fp(0, (n + 1) * 8, 0));
		put_word(b + (n + 1) * 8, fp(0, n * 8, 0));
		put_word(b + (n + 2) * 8, 0x5a5a5a5a5a5a5a5aull);
		segs[0] = b;
		lens[0] = (n + 3) * 8;
		rc = setp_segs(segs, lens, 1);
		/* The tail is a far cycle.
		 * Both clears fault and every word stays.
		 */
		if (rc == 0 || get_word(b) != sp(0, 0, 1) ||
		    get_word(b + n * 8) != fp(0, (n + 1) * 8, 0) ||
		    get_word(b + (n + 1) * 8) != fp(0, n * 8, 0) ||
		    get_word(b + (n + 2) * 8) != 0x5a5a5a5a5a5a5a5aull)
			bad(name);
	} else {
		put_word(b + n * 8, fp(1, 0, 0));
		put_word(b2, fp(0, n * 8, 0));
		put_word(b2 + 8, 0x5a5a5a5a5a5a5a5aull);
		segs[0] = b;
		segs[1] = b2;
		lens[0] = (n + 1) * 8;
		lens[1] = 16;
		rc = setp_segs(segs, lens, 2);
		if (rc == 0 || get_word(b) != sp(0, 0, 1) ||
		    get_word(b + n * 8) != fp(1, 0, 0) ||
		    get_word(b2) != fp(0, n * 8, 0) ||
		    get_word(b2 + 8) != 0x5a5a5a5a5a5a5a5aull)
			bad(name);
	}
	free(b);
	free(b2);
}

static void wrap_row(int ptrs, int wraps, int twoseg, const char *name)
{
	int words = wraps + 1 + ptrs + 2;
	char *b = (char *) calloc((size_t) words, 8u);
	char *b2 = twoseg ? (char *) calloc(2, 8u) : NULL;
	int i, rc;
	char *segs[2];
	int lens[2];

	if (!b || (twoseg && !b2)) {
		bad(name);
		free(b);
		free(b2);
		return;
	}
	for (i = 0; i < wraps; i++)
		put_word(b + i * 8, sp(0, 0, 1));
	put_word(b + wraps * 8, sp(0, 0, ptrs));
	if (!twoseg) {
		put_word(b + (wraps + 1) * 8, fp(0, (wraps + 2) * 8, 0));
		put_word(b + (wraps + 2) * 8, fp(0, (wraps + 1) * 8, 0));
		put_word(b + (words - 1) * 8, 0x5a5a5a5a5a5a5a5aull);
		segs[0] = b;
		lens[0] = words * 8;
		rc = setp_segs(segs, lens, 1);
		if (rc == 0 || get_word(b) != (wraps ? sp(0, 0, 1) : sp(0, 0, ptrs)) ||
		    get_word(b + (wraps + 1) * 8) != fp(0, (wraps + 2) * 8, 0) ||
		    get_word(b + (wraps + 2) * 8) != fp(0, (wraps + 1) * 8, 0) ||
		    get_word(b + (words - 1) * 8) != 0x5a5a5a5a5a5a5a5aull)
			bad(name);
	} else {
		put_word(b + (wraps + 1) * 8, fp(1, 0, 0));
		put_word(b2, fp(0, (wraps + 1) * 8, 0));
		put_word(b2 + 8, 0x5a5a5a5a5a5a5a5aull);
		segs[0] = b;
		segs[1] = b2;
		lens[0] = words * 8;
		lens[1] = 16;
		rc = setp_segs(segs, lens, 2);
		if (rc == 0 || get_word(b2) != fp(0, (wraps + 1) * 8, 0) ||
		    get_word(b2 + 8) != 0x5a5a5a5a5a5a5a5aull)
			bad(name);
	}
	free(b);
	free(b2);
}

static void page_words(const char *name, const uint64_t *w, int nwords,
		int seglen, int want_rc, const uint64_t *expect)
{
	char *seg = (char *) malloc((size_t) seglen + 8);
	int i, rc;
	char *segs[1];
	int lens[1];

	if (!seg) {
		bad(name);
		return;
	}
	memset(seg, 0x5a, (size_t) seglen + 8);
	for (i = 0; i < nwords; i++)
		put_word(seg + i * 8, w[i]);
	segs[0] = seg;
	lens[0] = seglen;
	rc = setp_segs(segs, lens, 1);
	if (rc != want_rc)
		bad(name);
	else {
		for (i = 0; i < nwords; i++) {
			if (get_word(seg + i * 8) != expect[i])
				bad(name);
		}
		for (i = 0; i < 8; i++) {
			if ((unsigned char) seg[seglen + i] != 0x5a)
				bad(name);
		}
	}
	free(seg);
}

struct far_job {
	int bad;
	int n;
};

static void *far_thread(void *arg)
{
	struct far_job *job = (struct far_job *) arg;
	int N = job->n;
	char *b = (char *) calloc((size_t) N, 8u);
	int i, rc;
	char *segs[1];
	int lens[1];

	if (!b) {
		job->bad = 1;
		return NULL;
	}
	for (i = 0; i < N - 1; i++)
		put_word(b + i * 8, fp(0, (i + 1) * 8, 0));
	put_word(b + (N - 1) * 8, fp(0, 0, 0));
	segs[0] = b;
	lens[0] = N * 8;
	rc = setp_segs(segs, lens, 1);
	if (rc == 0)
		job->bad = 1;
	else {
		for (i = 0; i < N - 1; i++) {
			if (get_word(b + i * 8) != fp(0, (i + 1) * 8, 0))
				job->bad = 1;
		}
		if (get_word(b + (N - 1) * 8) != fp(0, 0, 0))
			job->bad = 1;
	}
	free(b);
	return NULL;
}

static void thread_far_n(int n)
{
	pthread_t th[8];
	struct far_job job[8];
	int i;

	for (i = 0; i < 8; i++) {
		job[i].bad = 0;
		job[i].n = n;
		if (pthread_create(&th[i], NULL, far_thread, &job[i])) {
			bad("thr-far");
			job[i].bad = 1;
			th[i] = 0;
		}
	}
	for (i = 0; i < 8; i++) {
		if (th[i] && pthread_join(th[i], NULL))
			bad("thr-far");
		if (job[i].bad)
			bad("thr-far");
	}
}

static void dfar_chain(int n, const char *name)
{
	size_t words = (size_t) n * 3u + 1u;
	char *b = (char *) calloc(words, 8u);
	int i, rc;
	char *segs[1];
	int lens[1];

	if (!b) {
		bad(name);
		return;
	}
	for (i = 0; i < n; i++) {
		int base = i * 3;
		int last = i == n - 1;

		put_word(b + base * 8, fp(0, (base + 1) * 8, 1));
		put_word(b + (base + 1) * 8, fp(0, (base + 3) * 8, 0));
		put_word(b + (base + 2) * 8, last ? sp(0, 0, 0) : sp(0, 0, 1));
	}
	segs[0] = b;
	lens[0] = (int) (words * 8u);
	rc = setp_segs(segs, lens, 1);
	if (rc || !words_clear(b, (int) words, -1))
		bad(name);
	free(b);
}

static void sweep_rows(void)
{
	static const int ns[] = {2, 7, 16, 18, 20, 21, 64, 1000};
	static const int ls[] = {63, 64, 65, 66, 1000};
	static const int cs[] = {31, 32, 33, 34, 1000};
	static const uint64_t zero_in[] = {
		0x0000000700000001ull, 0x0000000100000004ull,
		0xa5a5a5a5a5a5a5a5ull, 0x5a5a5a5a5a5a5a5aull
	};
	static const uint64_t zero_out[] = {
		0, 0, 0, 0x5a5a5a5a5a5a5a5aull
	};
	static const uint64_t other_in[] = {
		0x0000000700000001ull, 0x0001000000000004ull, 0x43ull
	};
	static const uint64_t flush_in[] = {
		0x0000001700000001ull, 0x0000000100000004ull,
		0xaaaaaaaaaaaaaaaaull
	};
	static const uint64_t flush_out[] = {0, 0, 0};
	int i, p, w;
	char name[32];

	for (i = 0; i < 8; i++) {
		sprintf(name, "near-%d", ns[i]);
		near_row(ns[i], name);
		sprintf(name, "spine-%d", ns[i]);
		spine_row2(ns[i], 0, name);
		sprintf(name, "spine2-%d", ns[i]);
		spine_row2(ns[i], 1, name);
	}
	for (i = 0; i < 5; i++) {
		sprintf(name, "listc-%d", ls[i]);
		list_far_row(ls[i], name);
		sprintf(name, "compc-%d", cs[i]);
		comp_far_row(cs[i], name);
	}
	for (p = 1; p <= 8; p++) {
		for (w = 0; w <= 3; w++) {
			sprintf(name, "sw-%d-%d", p, w);
			wrap_row(p, w, 0, name);
			sprintf(name, "sw2-%d-%d", p, w);
			wrap_row(p, w, 1, name);
		}
	}
	page_words("zero-el", zero_in, 4, 32, 0, zero_out);
	page_words("other-el", other_in, 3, 24, -1, other_in);
	/* lp(0, 7, 2) is the composite whose body ends on the last word. */
	page_words("flush-end", flush_in, 3, 24, 0, flush_out);
	thread_far_n(256);
}

static void depth_one(int n, const char *kind)
{
	char name[32];

	sprintf(name, "%s-%d", kind, n);
	if (!strcmp(kind, "side"))
		side_chain(n, name);
	else if (!strcmp(kind, "fan"))
		fan_depth(n, name);
	else if (!strcmp(kind, "wide"))
		wide_chain(n, name);
	else if (!strcmp(kind, "plist"))
		plist_chain(n, name);
	else if (!strcmp(kind, "sil"))
		sil_chain(n, name);
	else if (!strcmp(kind, "p5"))
		p5_chain(n, name);
	else
		dfar_chain(n, name);
}

static void depth_cheap(void)
{
	static const int d[] = {66, 67, 100};
	static const int p5[] = {64, 65, 66, 67, 100};
	static const char *kinds[] = {"side", "fan", "wide", "plist", "sil"};
	int i, k;

	for (i = 0; i < 3; i++) {
		for (k = 0; k < 5; k++)
			depth_one(d[i], kinds[k]);
	}
	for (i = 0; i < 5; i++)
		depth_one(p5[i], "p5");
	for (i = 0; i < 3; i++)
		depth_one(d[i], "dfar");
}

static void depth_long(void)
{
	static const int d[] = {1000, 4000};
	static const char *kinds[] = {"side", "fan", "wide", "plist", "sil"};
	int i, k;

	for (i = 0; i < 2; i++) {
		for (k = 0; k < 5; k++)
			depth_one(d[i], kinds[k]);
		depth_one(d[i], "p5");
		depth_one(d[i], "dfar");
	}
}

/* Count field after the tag's low word is shifted.
 * Bit 29 is masked off.
 * Bits 30 and 31 do not fit in that word.
 * The low 32 bits are what the mask sees.
 * The maximum count with a pointer does not fit.
 */
static void count_row(const char *name, uint64_t count, int want)
{
	struct capn c;
	struct capn_segment seg;
	char b[40];
	char snap[32];
	uint64_t list = 0x0000001700000001ull;
	uint64_t tag = (count << 2) | (1ull << 48);
	uint64_t leaf = 0x0000000100000000ull;
	uint64_t pay = 0xa5a5a5a5a5a5a5a5ull;
	int rc;

	memset(b, 0x5a, sizeof b);
	put_word(b, list);
	put_word(b + 8, tag);
	put_word(b + 16, leaf);
	put_word(b + 24, pay);
	memcpy(snap, b, 32);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	seg.len = 32;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (want) {
		if (rc != -1 || memcmp(b, snap, 32) || (unsigned char) b[32] != 0x5a)
			bad(name);
	} else if (rc || get_word(b) || get_word(b + 8) ||
		   get_word(b + 16) != leaf || get_word(b + 24) != pay ||
		   (unsigned char) b[32] != 0x5a)
		bad(name);
	capn_free(&c);
}

static void count_rows(void)
{
	count_row("cbit29", 0x20000000ull, 0);
	count_row("cbit30", 0x40000000ull, 0);
	count_row("cbit31", 0x80000000ull, 0);
	count_row("cbitmax", 0x1fffffffull, -1);
}

static int segs_ok(char **segs, const int *lens, int nseg)
{
	int rc = setp_segs(segs, lens, nseg);

	return rc;
}

static void bystander_row(void)
{
	char s0[40], s1[8];
	char *segs[2];
	int lens[2];

	memset(s0, 0, sizeof s0);
	memset(s1, 0, sizeof s1);
	put_word(s0, 0x0000000100000000ull);
	put_word(s0 + 8, 0xa5a5a5a5a5a5a5a5ull);
	put_word(s0 + 16, 0x0000000100000000ull);
	put_word(s0 + 32, 0x5a5a5a5a5a5a5a5aull);
	put_word(s1, 0x1111111111111111ull);
	segs[0] = s0;
	segs[1] = s1;
	lens[0] = 40;
	lens[1] = 8;
	if (segs_ok(segs, lens, 2) || get_word(s0) || get_word(s0 + 8) ||
	    get_word(s0 + 16) != 0x0000000100000000ull || get_word(s0 + 24) ||
	    get_word(s0 + 32) != 0x5a5a5a5a5a5a5a5aull ||
	    get_word(s1) != 0x1111111111111111ull)
		bad("bystander");
}

static void far_word_row(void)
{
	char s0[16], s1[32], view[16];
	char *segs[2];
	int lens[2];
	struct capn c;
	struct capn_segment seg;
	capn_ptr p;

	memset(s0, 0, sizeof s0);
	memset(s1, 0, sizeof s1);
	put_word(s0, 2ull | (1ull << 32));
	put_word(s0 + 8, 0xa5a5a5a5a5a5a5a5ull);
	put_word(s1, 0x0000000100000000ull);
	put_word(s1 + 8, 0x1111111111111111ull);
	put_word(s1 + 16, 0x0000000100000000ull);
	segs[0] = s0;
	segs[1] = s1;
	lens[0] = 16;
	lens[1] = 32;
	if (segs_ok(segs, lens, 2) || get_word(s0) ||
	    get_word(s0 + 8) != 0xa5a5a5a5a5a5a5a5ull || get_word(s1) ||
	    get_word(s1 + 8) || get_word(s1 + 16) != 0x0000000100000000ull ||
	    get_word(s1 + 24)) {
		bad("far-word");
		return;
	}
	memset(view, 0, sizeof view);
	put_word(view, get_word(s1 + 16));
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	capn_init_malloc(&c);
	seg.data = view;
	seg.len = sizeof view;
	seg.cap = sizeof view;
	capn_append_segment(&c, &seg);
	p = capn_getp(capn_root(&c), 0, 1);
	if (p.datasz != 8)
		bad("far-word");
	capn_free(&c);
}

static void data_cycle_row(void)
{
	char b[24];
	char *segs[1];
	int lens[1];
	int dw, ptrs;

	memset(b, 0, sizeof b);
	put_word(b, 0x0001000100000000ull);
	put_word(b + 8, 0x1111111111111111ull);
	put_word(b + 16, 0x00010000fffffff4ull);
	segs[0] = b;
	lens[0] = 24;
	if (segs_ok(segs, lens, 1) || get_word(b) || get_word(b + 8) ||
	    get_word(b + 16))
		bad("data-cyc");
	for (dw = 0; dw <= 3; dw++) {
		for (ptrs = 1; ptrs <= 5; ptrs++) {
			int n = 1 + dw + ptrs;
			int back = -(dw + 2);
			int i, rc;
			char *buf = (char *) calloc((size_t) n, 8);
			char name[32];

			if (!buf) {
				bad("cyc-sweep");
				return;
			}
			put_word(buf, sp(0, dw, ptrs));
			for (i = 0; i < dw; i++)
				put_word(buf + (size_t) (1 + i) * 8u,
					0x1111111111111111ull);
			put_word(buf + (size_t) (1 + dw + ptrs - 1) * 8u,
				sp(back, 0, 1));
			segs[0] = buf;
			lens[0] = n * 8;
			rc = segs_ok(segs, lens, 1);
			sprintf(name, "cyc-%d-%d", dw, ptrs);
			if (rc)
				bad(name);
			else {
				for (i = 0; i < n; i++) {
					if (get_word(buf + (size_t) i * 8u))
						bad(name);
				}
			}
			free(buf);
		}
	}
}

static void *deep_long_thread(void *p)
{
	(void) p;
	deep_long();
	return NULL;
}

/* One continuation slot.
 * The other slots are empty, the same next list, a shared list, a struct,
 * or a composite.
 * Far shapes put a far pad in front of every list after the root.
 */
enum {
	FAN_SLOT0 = 0,
	FAN_LAST = 1,
	FAN_ALL = 2,
	FAN_BOTH = 3,
	FAN_STRUCT = 4,
	FAN_COMP = 5,
	FAN_FAR = 6,
	FAN_DFAR = 7
};

static void putu(uint64_t *w, int i, uint64_t v)
{
	w[i] = capn_flip64(v);
}

static int fan_cont(int shape, int count)
{
	if (shape == FAN_LAST)
		return count - 1;
	return 0;
}

static int fan_build(int depth, int count, int shape, uint64_t *w, int cap,
		int *leaf_at, int *canary_at)
{
	int far = shape == FAN_FAR || shape == FAN_DFAR;
	int dfar = shape == FAN_DFAR;
	int padw = dfar ? 2 : 1;
	int total = 1 + depth * (far ? count + padw : count) + 8;
	int body0 = 1;
	int i, s;
	int leaf, canary, list_at, comp_at, struct_at;

	if (depth < 1 || count < 1 || count > 16 || total > cap)
		return -1;
	memset(w, 0, (size_t) total * 8u);
	putu(w, 0, lp(0, 6, count));
	list_at = total - 6;
	struct_at = total - 4;
	comp_at = total - 3;
	leaf = total - 2;
	canary = total - 1;
	putu(w, list_at, lp(0, 6, 1));
	putu(w, list_at + 1, sp(0, 1, 0));
	w[list_at + 2] = capn_flip64(0xa5a5a5a5a5a5a5a5ull);
	w[struct_at] = capn_flip64(0xa5a5a5a5a5a5a5a5ull);
	putu(w, comp_at, sp(1, 1, 0));
	w[comp_at + 1] = capn_flip64(0xa5a5a5a5a5a5a5a5ull);
	w[leaf] = capn_flip64(0xa5a5a5a5a5a5a5a5ull);
	w[canary] = capn_flip64(0x5a5a5a5a5a5a5a5aull);
	for (i = 0; i < depth; i++) {
		int body = far ? (i == 0 ? body0 : body0 + i * (count + padw))
			: body0 + i * count;
		int next_body = -1, next_ptr = -1;
		int cs = fan_cont(shape, count);

		if (i + 1 < depth) {
			if (far) {
				next_body = body0 + (i + 1) * (count + padw);
				next_ptr = next_body - padw;
				if (dfar) {
					putu(w, next_ptr, fp(0, next_body * 8, 0));
					putu(w, next_ptr + 1, lp(0, 6, count));
				} else
					putu(w, next_ptr, lp(0, 6, count));
			} else
				next_body = body + count;
		}
		for (s = 0; s < count; s++) {
			int at = body + s;
			int off;

			if (i + 1 == depth && s == cs) {
				off = leaf - (at + 1);
				putu(w, at, sp(off, 1, 0));
				continue;
			}
			if (i + 1 < depth && s == cs) {
				if (dfar)
					putu(w, at, fp(0, next_ptr * 8, 1));
				else if (far)
					putu(w, at, fp(0, next_ptr * 8, 0));
				else {
					off = next_body - (at + 1);
					putu(w, at, lp(off, 6, count));
				}
				continue;
			}
			if (i + 1 < depth && shape == FAN_ALL) {
				off = next_body - (at + 1);
				putu(w, at, lp(off, 6, count));
				continue;
			}
			if (shape == FAN_BOTH && count > 1 && s == 1) {
				off = (list_at + 1) - (at + 1);
				putu(w, at, lp(off, 6, 1));
				continue;
			}
			if (shape == FAN_STRUCT && count > 1 && s == 1) {
				off = struct_at - (at + 1);
				putu(w, at, sp(off, 1, 0));
				continue;
			}
			if (shape == FAN_COMP && count > 1 && s == 1) {
				off = comp_at - (at + 1);
				putu(w, at, lp(off, 7, 1));
			}
		}
	}
	*leaf_at = leaf;
	*canary_at = canary;
	return total;
}

struct fan_job {
	struct capn *c;
	int rc;
};

static void *fan_thr(void *p)
{
	struct fan_job *j = p;

	j->rc = capn_setp(capn_root(j->c), 0, nul());
	return NULL;
}

static int fan_clear(struct capn *c, int on_thread)
{
	if (!on_thread)
		return capn_setp(capn_root(c), 0, nul());
	{
		pthread_t th;
		pthread_attr_t at;
		struct fan_job j;

		j.c = c;
		j.rc = 99;
		if (pthread_attr_init(&at))
			return 97;
		if (pthread_attr_setstacksize(&at, 64 * 1024) ||
		    pthread_create(&th, &at, fan_thr, &j)) {
			pthread_attr_destroy(&at);
			return 97;
		}
		pthread_join(th, NULL);
		pthread_attr_destroy(&at);
		return j.rc;
	}
}

static void fan_one(int depth, int count, int shape, int on_thread)
{
	static const char *names[] = {
		"slot0", "last", "all", "both", "struct", "comp", "far", "dfar"
	};
	int cap = 1 + depth * (count + 2) + 16;
	uint64_t *w = (uint64_t *) calloc((size_t) cap, 8);
	uint64_t *snap = (uint64_t *) calloc((size_t) cap, 8);
	int n, leaf, canary, rc;
	struct capn c;
	struct capn_segment seg;
	char name[64];
	uint64_t canary_word;

	sprintf(name, "fan-%s-c%d-d%d-%s", names[shape], count, depth,
		on_thread ? "th" : "main");
	if (!w || !snap) {
		bad(name);
		free(w);
		free(snap);
		return;
	}
	n = fan_build(depth, count, shape, w, cap, &leaf, &canary);
	if (n < 0) {
		bad(name);
		free(w);
		free(snap);
		return;
	}
	canary_word = w[canary];
	memcpy(snap, w, (size_t) n * 8u);
	memset(&c, 0, sizeof c);
	capn_init_malloc(&c);
	memset(&seg, 0, sizeof seg);
	seg.data = (char *) w;
	seg.len = (size_t) n * 8u;
	seg.cap = seg.len;
	capn_append_segment(&c, &seg);
	rc = fan_clear(&c, on_thread);
	if (rc != 0 || w[leaf] != 0 || w[canary] != canary_word)
		bad(name);
	if (rc != 0 && memcmp(w, snap, (size_t) n * 8u) != 0)
		bad(name);
	capn_free(&c);
	free(w);
	free(snap);
}

static void fan_rows(void)
{
	static const int depths[] = {4000, 12000};
	int t, d, count, shape;

	for (t = 0; t < 2; t++) {
		for (d = 0; d < 2; d++) {
			for (count = 1; count <= 4; count++) {
				for (shape = 0; shape < 8; shape++)
					fan_one(depths[d], count, shape, t);
			}
		}
	}
}

/* Same shapes as the depth-4000 rows, at the longer lengths. */
static void heavy_rows(void)
{
	pthread_t th;
	pthread_attr_t at;

	far_hops(80000, "far80k");
	long_chain(80000, "chain80k");
	off1_row(80000, "off1-80k");
	spine_long(80000, "spine80k");
	p3_row(80000, "p3-80k");
	depth_long();
	thread_far_n(8000);
	if (pthread_attr_init(&at) || pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, deep_long_thread, NULL)) {
		bad("thread-long");
	} else {
		pthread_join(th, NULL);
	}
	pthread_attr_destroy(&at);
}

static void data_chain_row(void)
{
	enum { N = 32 };
	char b[(N * 2 + 1) * 8];
	char *segs[1];
	int lens[1];
	int i, rc;

	memset(b, 0x5a, sizeof b);
	for (i = 0; i < N - 1; i++) {
		put_word(b + (i * 2) * 8, sp(0, 1, 1));
		put_word(b + (i * 2 + 1) * 8, 0xa5a5a5a5a5a5a5a5ull);
	}
	put_word(b + ((N - 1) * 2) * 8, sp(0, 1, 0));
	put_word(b + ((N - 1) * 2 + 1) * 8, 0xa5a5a5a5a5a5a5a5ull);
	segs[0] = b;
	lens[0] = N * 2 * 8;
	rc = setp_segs(segs, lens, 1);
	if (rc || !words_clear(b, N * 2, -1) ||
	    get_word(b + N * 2 * 8) != 0x5a5a5a5a5a5a5a5aull)
		bad("data-chain");
}

static void hole_row(void)
{
	char b[8 * 8];
	char *segs[1];
	int lens[1];
	int rc;

	/* One-word hole in front of a zero-pointer data body.
	 * 1.4.0 leaves that tag.
	 * A list word and an offset-0 bystander stay.
	 */
	memset(b, 0x5a, sizeof b);
	put_word(b + 0, sp(0, 0, 1));
	put_word(b + 8, sp(1, 1, 0));
	put_word(b + 16, sp(0, 1, 0));
	put_word(b + 24, 0xa5a5a5a5a5a5a5a5ull);
	put_word(b + 32, 0x1111111111111111ull);
	put_word(b + 40, 0x0000000100000000ull);
	segs[0] = b;
	lens[0] = 6 * 8;
	rc = setp_segs(segs, lens, 1);
	if (rc || get_word(b) || get_word(b + 8) ||
	    get_word(b + 16) != 0x0000000100000000ull || get_word(b + 24) ||
	    get_word(b + 32) != 0x1111111111111111ull ||
	    get_word(b + 40) != 0x0000000100000000ull ||
	    get_word(b + 48) != 0x5a5a5a5a5a5a5a5aull)
		bad("fan-hole");
}

static void *dfar_deep_thread(void *p)
{
	(void) p;
	dfar_chain(8000, "dfar-8k");
	return NULL;
}

static void raw_row(const char *name, const uint64_t *in, int words,
		int seglen, int want, const uint64_t *exp)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	int i, rc;

	if (!b) {
		bad(name);
		return;
	}
	memset(b, 0x5a, (size_t) (words + 1) * 8u);
	for (i = 0; i < words; i++)
		put_word(b + (size_t) i * 8u, in[i]);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) seglen * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != want)
		bad(name);
	for (i = 0; i < words; i++) {
		if (get_word(b + (size_t) i * 8u) != exp[i])
			bad(name);
	}
	if ((unsigned char) b[words * 8] != 0x5a)
		bad(name);
	capn_free(&c);
	free(b);
}

/* Data word looks like a struct pointer.
 * Every object word becomes 0.
 * The word after the chain stays.
 */
static void chain_depth_row(int depth)
{
	int n = 2 * depth + 1;
	char *b = (char *) calloc((size_t) n + 1u, 8u);
	struct capn c;
	struct capn_segment seg;
	int i, rc;
	char name[32];

	sprintf(name, "chaind-%d", depth);
	if (!b) {
		bad(name);
		return;
	}
	for (i = 0; i < depth; i++) {
		put_word(b + (size_t) i * 16u, sp(0, 1, 1));
		put_word(b + (size_t) i * 16u + 8u, 0x0000000100000004ull);
	}
	memset(b + (size_t) n * 8u, 0x5a, 8);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (n + 1) * 8u);
	seg.len = (size_t) n * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc)
		bad(name);
	for (i = 0; i < n; i++) {
		if (get_word(b + (size_t) i * 8u))
			bad(name);
	}
	if ((unsigned char) b[(size_t) n * 8u] != 0x5a)
		bad(name);
	capn_free(&c);
	free(b);
}

/* Eight words end at a guard page.
 * The out of range body is not written.
 */
static void guard_over_row(void)
{
	long pagesz = sysconf(_SC_PAGESIZE);
	char *map, *segp;
	pid_t pid;
	int st = 0;

	if (pagesz < 64) {
		bad("guard-over");
		return;
	}
	map = (char *) mmap(NULL, (size_t) pagesz * 2u, PROT_READ | PROT_WRITE,
			MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (map == MAP_FAILED) {
		bad("guard-over");
		return;
	}
	if (mprotect(map + pagesz, (size_t) pagesz, PROT_NONE)) {
		bad("guard-over");
		munmap(map, (size_t) pagesz * 2u);
		return;
	}
	segp = map + pagesz - 64;
	pid = fork();
	if (pid == 0) {
		struct capn c;
		struct capn_segment seg;
		int i, rc;

		memset(segp, 0xAB, 64);
		put_word(segp, 100ull << 32);
		capn_init_malloc(&c);
		attach(&c, &seg, segp, 64);
		seg.len = 64;
		rc = capn_setp(capn_root(&c), 0, nul());
		if (rc || get_word(segp))
			_exit(1);
		for (i = 8; i < 64; i++) {
			if ((unsigned char) segp[i] != 0xAB)
				_exit(1);
		}
		_exit(0);
	}
	if (pid < 0 || waitpid(pid, &st, 0) < 0 ||
	    !WIFEXITED(st) || WEXITSTATUS(st) != 0)
		bad("guard-over");
	munmap(map, (size_t) pagesz * 2u);
}

/* The clear allocates the two copy stacks and no further block. */
static void copy_stack_row(void)
{
#if !ZERO_ASAN
	struct capn c;
	struct capn_segment seg;
	char b[24];
	int rc;

	if (under_vg())
		return;
	memset(b, 0, sizeof b);
	put_word(b, sp(0, 1, 1));
	put_word(b + 8, 0x1111);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	malloc_calls = 0;
	malloc_bytes = 0;
	malloc_arm = 1;
	rc = capn_setp(capn_root(&c), 0, nul());
	malloc_arm = 0;
	if (rc || malloc_calls != 2)
		bad("copy-stacks");
	capn_free(&c);
#else
	(void) 0;
#endif
}

/* Layouts of at most eight words whose body covers the pointer.
 * A C++ 1.4.0 success is matched byte for byte.
 * A C++ 1.4.0 throw returns -1 with every byte unchanged.
 * A C++ 1.4.0 fault keeps the bytes of the walk that ignores overlap.
 */
struct ov_exp {
	int32_t rc;
	uint8_t sig;
	uint8_t can;
	uint8_t pad[2];
	uint64_t w[8];
};

static struct ov_exp *ov_tab;
static int ov_n;
static sigjmp_buf ov_jmp;

#ifndef OV_EXPECT_PATH
#define OV_EXPECT_PATH "tests/overlap-expect.bin"
#endif

#if defined(__has_feature)
# if __has_feature(address_sanitizer)
#  define OV_ASAN_JMP 1
# endif
#endif
#if defined(__SANITIZE_ADDRESS__)
# define OV_ASAN_JMP 1
#endif
#if OV_ASAN_JMP
extern void __asan_handle_no_return(void);
#define ov_asan_jmp() __asan_handle_no_return()
#else
#define ov_asan_jmp() ((void) 0)
#endif

static void ov_fault(int sig)
{
	(void) sig;
	ov_asan_jmp();
	siglongjmp(ov_jmp, 1);
}

static uint32_t ov_le32(const unsigned char *p)
{
	return (uint32_t) p[0]
		| ((uint32_t) p[1] << 8)
		| ((uint32_t) p[2] << 16)
		| ((uint32_t) p[3] << 24);
}

static uint64_t ov_le64(const unsigned char *p)
{
	return (uint64_t) ov_le32(p) | ((uint64_t) ov_le32(p + 4) << 32);
}

/* The table is little-endian so a big-endian host reads the same rows. */
static int ov_load(FILE *fp, long sz)
{
	unsigned char *raw;
	long i;

	if (sz != 23010L * 72L)
		return 1;
	raw = (unsigned char *) malloc((size_t) sz);
	ov_tab = (struct ov_exp *) malloc(23010 * sizeof *ov_tab);
	if (!raw || !ov_tab || fread(raw, (size_t) sz, 1, fp) != 1)
		return 1;
	for (i = 0; i < 23010L; i++) {
		const unsigned char *p = raw + i * 72L;
		int k;

		ov_tab[i].rc = (int32_t) ov_le32(p);
		ov_tab[i].sig = p[4];
		ov_tab[i].can = p[5];
		for (k = 0; k < 8; k++)
			ov_tab[i].w[k] = ov_le64(p + 8 + (size_t) k * 8u);
	}
	free(raw);
	return 0;
}

static void ov_one(const uint64_t *w)
{
	char b[96];
	struct capn c;
	struct capn_segment seg;
	capn_ptr root, nil;
	const struct ov_exp *exp;
	int i, rc, sig;

	if (!ov_tab || ov_n < 0)
		return;
	exp = &ov_tab[ov_n];
	memset(b, 0x5a, sizeof b);
	for (i = 0; i < 8; i++)
		put_word(b + (size_t) i * 8u, w[i]);
	if (sigsetjmp(ov_jmp, 1)) {
		rc = -1000;
		sig = 11;
	} else {
		memset(&c, 0, sizeof c);
		memset(&seg, 0, sizeof seg);
		seg.data = b;
		seg.cap = sizeof b;
		seg.len = 64;
		seg.capn = &c;
		c.seglist = &seg;
		c.segnum = 1;
		memset(&root, 0, sizeof root);
		root.type = CAPN_STRUCT;
		root.seg = &seg;
		root.data = b;
		root.ptrs = 1;
		memset(&nil, 0, sizeof nil);
		rc = lib_setp(root, 0, nil);
		sig = 0;
	}
	{
		int erc = exp->rc;
		int esig = exp->sig;

		/* A crash row returns -1 and does not signal. */
		if (esig == 11) {
			erc = -1;
			esig = 0;
		}
		if (rc != erc || (uint8_t) sig != (uint8_t) esig ||
		    (unsigned char) b[64] != exp->can) {
			fprintf(stderr, "ov %d rc %d sig %d\n", ov_n, rc, sig);
			ov_n = -1;
		}
	}
	if (ov_n >= 0) {
		for (i = 0; i < 8; i++) {
			if (get_word(b + (size_t) i * 8u) != exp->w[i]) {
				fprintf(stderr, "ov %d word %d\n", ov_n, i);
				ov_n = -1;
			}
		}
	}
	if (ov_n >= 0)
		ov_n++;
}

static void ov_emit(const uint64_t *w, void *ud)
{
	(void) ud;
	ov_one(w);
}

/* The alternate stack is disabled before the thread returns. */
static void ov_alt_off(void *alt)
{
	stack_t off;

	off.ss_sp = NULL;
	off.ss_size = 0;
	off.ss_flags = SS_DISABLE;
	sigaltstack(&off, NULL);
	free(alt);
}

static int overlap_body(void)
{
	stack_t ss;
	struct sigaction sa;
	FILE *fp;
	long sz;
	int bad_rows;

	fp = fopen(OV_EXPECT_PATH, "rb");
	if (!fp)
		return 1;
	if (fseek(fp, 0, SEEK_END))
		return 1;
	sz = ftell(fp);
	if (fseek(fp, 0, SEEK_SET))
		return 1;
	if (ov_load(fp, sz))
		return 1;
	fclose(fp);
	ss.ss_sp = malloc(1 << 16);
	ss.ss_size = 1 << 16;
	ss.ss_flags = 0;
	if (!ss.ss_sp || sigaltstack(&ss, NULL)) {
		free(ss.ss_sp);
		return 1;
	}
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = ov_fault;
	sa.sa_flags = SA_ONSTACK | SA_NODEFER;
	if (sigaction(SIGSEGV, &sa, NULL)) {
		ov_alt_off(ss.ss_sp);
		return 1;
	}
	ov_n = 0;
	ov_each_layout(ov_emit, NULL);
	bad_rows = ov_n != 23010;
	ov_alt_off(ss.ss_sp);
	if (bad_rows)
		return 1;
	return 0;
}

static void *overlap_thread(void *p)
{
	(void) p;
	return (void *) (intptr_t) overlap_body();
}

static void overlap_rows(void)
{
	pid_t pid;
	int st;

	pid = fork();
	if (pid < 0) {
		bad("overlap");
		return;
	}
	if (!pid) {
		pthread_t th;
		pthread_attr_t at;
		void *ret;

		/* The sweep runs on a 64 KiB stack.
		 * A cycle returns and the bytes match this stack.
		 */
		if (!pthread_attr_init(&at)) {
			if (!pthread_attr_setstacksize(&at, 64 * 1024) &&
			    !pthread_create(&th, &at, overlap_thread, NULL)) {
				pthread_attr_destroy(&at);
				if (pthread_join(th, &ret))
					_exit(1);
				_exit(ret != NULL);
			}
			pthread_attr_destroy(&at);
		}
		_exit(1);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st))
		bad("overlap");
}

static void two_seg_row(const char *name, const uint64_t *a, int na,
		const uint64_t *b, int nb, int want,
		const uint64_t *ea, const uint64_t *eb)
{
	struct capn c;
	struct capn_segment s0, s1;
	capn_ptr z;
	char *ba, *bb;
	int i, rc;

	ba = (char *)malloc((size_t)na * 8u);
	bb = (char *)malloc((size_t)nb * 8u);
	if (!ba || !bb) {
		bad(name);
		free(ba);
		free(bb);
		return;
	}
	for (i = 0; i < na; i++)
		put_word(ba + (size_t)i * 8u, a[i]);
	for (i = 0; i < nb; i++)
		put_word(bb + (size_t)i * 8u, b[i]);
	capn_init_malloc(&c);
	attach(&c, &s0, ba, (size_t)na * 8u);
	attach(&c, &s1, bb, (size_t)nb * 8u);
	memset(&z, 0, sizeof z);
	rc = capn_setp(capn_root(&c), 0, z);
	if (rc != want)
		bad(name);
	for (i = 0; i < na; i++) {
		if (get_word(ba + (size_t)i * 8u) != ea[i])
			bad(name);
	}
	for (i = 0; i < nb; i++) {
		if (get_word(bb + (size_t)i * 8u) != eb[i])
			bad(name);
	}
	capn_free(&c);
	free(ba);
	free(bb);
}

static void far_stack_row(void)
{
	pid_t pid;
	int st = 0;

	pid = fork();
	if (pid < 0) {
		bad("far-stack");
		return;
	}
	if (!pid) {
		struct rlimit rl;
		struct capn c;
		struct capn_segment seg;
		capn_ptr z;
		char *b;
		int hops = 100000, i, rc, dirty = 0, limited;

		rl.rlim_cur = 64 * 1024;
		rl.rlim_max = 64 * 1024;
		if (setrlimit(RLIMIT_STACK, &rl))
			_exit(2);
		/* The long chain faults only when the soft limit stuck. */
		limited = getrlimit(RLIMIT_STACK, &rl) == 0 &&
			rl.rlim_cur <= 64 * 1024;
		b = (char *)malloc((size_t)(hops + 2) * 8u);
		if (!b)
			_exit(2);
		memset(b, 0, (size_t)(hops + 2) * 8u);
		for (i = 0; i < hops; i++)
			put_word(b + (size_t)i * 8u, fp(0, (i + 1) * 8, 0));
		put_word(b + (size_t)hops * 8u, sp(0, 0, 0));
		capn_init_malloc(&c);
		attach(&c, &seg, b, (size_t)(hops + 2) * 8u);
		memset(&z, 0, sizeof z);
		rc = capn_setp(capn_root(&c), 0, z);
		for (i = 0; i < hops; i++) {
			if (get_word(b + (size_t)i * 8u) != fp(0, (i + 1) * 8, 0))
				dirty = 1;
		}
		if (limited) {
			if (rc == 0 || dirty)
				_exit(1);
		} else if (rc != 0 || !dirty) {
			_exit(1);
		}
		/* A short chain still clears on that limit. */
		for (i = 0; i < 64; i++)
			put_word(b + (size_t)i * 8u, fp(0, (i + 1) * 8, 0));
		put_word(b + 64 * 8, 0);
		seg.len = 66 * 8;
		rc = capn_setp(capn_root(&c), 0, z);
		if (rc)
			_exit(3);
		_exit(0);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st))
		bad("far-stack");
}

static void byte_eq_row(void)
{
	uint64_t state = 0x123456789abcdefull;
	int n;

	for (n = 0; n < 48; n++) {
		uint64_t in[8], snap[8];
		char buf[64];
		struct capn c;
		struct capn_segment seg;
		capn_ptr z;
		int i, rc;
		char name[32];

		for (i = 0; i < 8; i++) {
			state = state * 6364136223846793005ull + 1ull;
			in[i] = state;
		}
		memcpy(snap, in, sizeof snap);
		for (i = 0; i < 8; i++)
			put_word(buf + i * 8, in[i]);
		capn_init_malloc(&c);
		attach(&c, &seg, buf, 64);
		memset(&z, 0, sizeof z);
		rc = capn_setp(capn_root(&c), 0, z);
		sprintf(name, "rnd-%d", n);
		if (rc == -1) {
			for (i = 0; i < 8; i++) {
				if (get_word(buf + i * 8) != snap[i])
					bad(name);
			}
		}
		capn_free(&c);
	}
}

static void vote_rows(void)
{
	uint64_t in[8], exp[8];
	uint64_t a[4], b[4], ea[4], eb[4];
	int i, dw, ps;

	in[0] = 0x0a;
	in[1] = 0x02;
	raw_row("far-2w", in, 2, 2, -1, in);

	memset(in, 0x5a, sizeof in);
	in[0] = 0x00070003fffffffcull;
	for (i = 1; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("off-7-3", in, 8, 8, -1, in);

	in[0] = 0x00010007fffffffcull;
	for (i = 1; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("off-1-7", in, 8, 8, -1, in);

	for (dw = 1; dw <= 3; dw++) {
		for (ps = 1; ps <= 4; ps++) {
			char name[32];

			in[0] = sp(-1, dw, ps);
			for (i = 1; i < 8; i++)
				in[i] = 0x5a5a5a5a5a5a5a5aull;
			sprintf(name, "offm-%d-%d", dw, ps);
			raw_row(name, in, 8, 8, -1, in);
		}
	}

	in[0] = 0xe;
	in[1] = 0x1a;
	in[2] = 3;
	in[3] = 0x2222222222222222ull;
	raw_row("dfar-other", in, 4, 4, -1, in);

	in[2] = 0;
	exp[0] = 0;
	exp[1] = 0;
	exp[2] = 0;
	exp[3] = 0x2222222222222222ull;
	raw_row("dfar-empty", in, 4, 4, 0, exp);

	in[2] = sp(0, 1, 0);
	in[3] = 0x1111111111111111ull;
	exp[0] = exp[1] = exp[2] = exp[3] = 0;
	raw_row("dfar-struct", in, 4, 4, 0, exp);

	in[2] = lp(0, 3, 1);
	in[3] = 0x2222222222222222ull;
	raw_row("dfar-list", in, 4, 4, 0, exp);

	in[2] = 0x02;
	in[3] = 0;
	raw_row("dfar-far", in, 4, 4, -1, in);

	in[0] = lp(0, 6, 4);
	for (i = 1; i <= 4; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("list-5a", in, 5, 5, -1, in);

	in[0] = 0x3a;
	in[1] = 0x00010002fffffffcull;
	in[2] = 0x327617c1d5974e59ull;
	for (i = 3; i < 7; i++)
		in[i] = 0;
	in[7] = 7;
	raw_row("rnd-17", in, 8, 8, -1, in);

	in[0] = 0x00010002fffffffcull;
	in[1] = 0x00010002fffffffcull;
	in[2] = 0x0001000200000000ull;
	in[3] = 0;
	in[4] = 0;
	in[5] = 2ull | (2684356488ull << 32);
	in[6] = 0;
	in[7] = 0;
	raw_row("rnd-10", in, 8, 8, -1, in);

	{
		uint64_t nest[40];
		char *buf;
		struct capn c;
		struct capn_segment seg;
		capn_ptr z;
		int rc;

		for (i = 0; i < 10; i++) {
			nest[4 * i] = sp(0, 0, 2);
			nest[4 * i + 1] = i == 9 ? sp(-2, 0, 2) : sp(2, 0, 2);
			nest[4 * i + 2] = 0;
			nest[4 * i + 3] = 0;
		}
		buf = (char *)malloc(40 * 8);
		if (!buf) {
			bad("nest10");
		} else {
			for (i = 0; i < 40; i++)
				put_word(buf + i * 8, nest[i]);
			capn_init_malloc(&c);
			attach(&c, &seg, buf, 40 * 8);
			memset(&z, 0, sizeof z);
			rc = capn_setp(capn_root(&c), 0, z);
			if (rc != -1)
				bad("nest10");
			for (i = 0; i < 40; i++) {
				if (get_word(buf + i * 8) != nest[i])
					bad("nest10");
			}
			capn_free(&c);
			free(buf);
		}
	}

	a[0] = 0xe;
	a[1] = 0x0000000100000002ull;
	a[2] = 0;
	a[3] = 0;
	b[0] = 0x0000000400000003ull;
	ea[0] = ea[1] = ea[2] = 0;
	ea[3] = 0;
	eb[0] = b[0];
	two_seg_row("dfar-cap", a, 4, b, 1, 0, ea, eb);

	/* Far in segment 1, pad in segment 0, tag is a capability. */
	a[0] = fp(1, 0, 1);
	a[1] = 0;
	b[0] = fp(1, 16, 0);
	b[1] = 3ull | (4ull << 32);
	ea[0] = 0;
	ea[1] = 0;
	eb[0] = 0;
	eb[1] = 0;
	/* Tag other throws and leaves every word. */
	ea[0] = a[0];
	eb[0] = b[0];
	eb[1] = b[1];
	two_seg_row("xdf-cap-0", a, 2, b, 2, -1, ea, eb);

	byte_eq_row();
	far_stack_row();
}

static void panel_rows(void)
{
	uint64_t in[8], exp[8];
	int d;

	in[0] = sp(0, 1, 1);
	in[1] = 0x1111111111111111ull;
	in[2] = 3ull | (4ull << 32);
	raw_row("cap-child", in, 3, 3, -1, in);

	in[0] = sp(0, 0, 1);
	in[1] = 0x00010000fffffffcull;
	exp[0] = 0;
	exp[1] = 0;
	raw_row("self-ptr", in, 2, 2, 0, exp);

	in[0] = 0x0001000000000000ull;
	in[1] = 0x00010000fffffffcull;
	in[2] = 0x5a5a5a5a5a5a5a5aull;
	exp[0] = 0;
	exp[1] = 0;
	exp[2] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("self-body", in, 3, 3, 0, exp);

	in[0] = 100ull << 32;
	exp[0] = 0;
	for (d = 1; d < 8; d++) {
		in[d] = 0xababababababababull;
		exp[d] = in[d];
	}
	raw_row("over-8", in, 8, 8, 0, exp);

	in[0] = 0x0000001600000001ull;
	in[1] = 0x00000001fffffff8ull;
	in[2] = 0x0000000100000004ull;
	in[3] = 0;
	in[4] = 0xa5a5a5a5a5a5a5a5ull;
	in[5] = 0x5a5a5a5a5a5a5a5aull;
	exp[0] = exp[1] = exp[2] = exp[3] = exp[4] = 0;
	exp[5] = in[5];
	raw_row("list-cover", in, 6, 5, 0, exp);

	for (d = 1; d <= 64; d++)
		chain_depth_row(d);
	chain_depth_row(40000);
	chain_depth_row(100000);
	guard_over_row();
	copy_stack_row();
}

int main(void) {
	pthread_t th;
	pthread_attr_t at;

	if (getenv("ZERO_LISTS")) {
		fan_rows();
		if (fails) {
			fprintf(stderr, "%d failed\n", fails);
			return 1;
		}
		printf("zero overwrite ok\n");
		return 0;
	}
	if (getenv("ZERO_HEAVY")) {
		heavy_rows();
		if (fails) {
			fprintf(stderr, "%d failed\n", fails);
			return 1;
		}
		printf("zero overwrite ok\n");
		return 0;
	}

	struct_row(); data_row(); ptrlist_row(); composite_row();
	wire("far", far_fill, 32, 0, 0, 0, 24, 24);
	wire("double", dbl_fill, 40, 0, 0, 0, 32, 32);
	wire("padfar", pad_fill, 48, 1, 0, 0, 40, 40);
	cap_row(); self_row(); shared_row(); twice_row();
	wire("null-el", null_fill, 48, 0, 1, 16, 24, 40);
	wire("deep", deep_fill, 70 * 8, 0, 0, 63 * 8, 40, 68 * 8);
	reject_row();
	image_rows();
	prefix_rows();
	chain_row(64, "d64"); chain_row(65, "d65"); chain_row(70, "d70");
	limit_row(); el_row();
	short_row(0, 1, 1, "s1ptr");
	short_row(0, 1, 0, "s1data");
	short_row(8, 0, 1, "s0");
	excess_row(0, 1, "x0"); excess_row(8, 1, "x1");
	excess_row(0, 2, "n0"); excess_row(8, 2, "n1");
	member_row(); nullalloc_row();
	if (pthread_attr_init(&at) || pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, deep_thread, NULL)) {
		bad("thread");
	} else {
		pthread_join(th, NULL);
	}
	pthread_attr_destroy(&at);
	count_rows();
	bystander_row();
	data_chain_row();
	hole_row();
	{
		pthread_t dh;
		pthread_attr_t da;

		if (pthread_attr_init(&da) ||
		    pthread_attr_setstacksize(&da, 64 * 1024) ||
		    pthread_create(&dh, &da, dfar_deep_thread, NULL))
			bad("dfar-8k");
		else
			pthread_join(dh, NULL);
		pthread_attr_destroy(&da);
	}
	far_word_row();
	data_cycle_row();
	sweep_rows();
	depth_cheap();
	overlap_rows();
	panel_rows();
	vote_rows();
	if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
	printf("zero overwrite ok\n");
	return 0;
}
