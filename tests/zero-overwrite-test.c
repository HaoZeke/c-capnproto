/* Overwrite zeroes the old object, then copies. Bytes match the
 * Cap'n Proto C++ 1.4.0 oracle, except the rejected composite: the
 * reader refuses that list, so its body and neighbour stay. */
#include "capnp_c.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static int fails;
static void bad(const char *s) { fprintf(stderr, "fail %s\n", s); fails++; }
static capn_ptr nul(void) { capn_ptr z; memset(&z, 0, sizeof z); return z; }
static void put_word(char *p, uint64_t v) {
	uint64_t x = capn_flip64(v); memcpy(p, &x, 8);
}
static int isa(const char *p, int n, unsigned char v) {
	int i; for (i = 0; i < n; i++) if ((unsigned char)p[i] != v) return 0;
	return 1;
}
static void chk(const char *n, const char *p, int len, unsigned char v) {
	if (!isa(p, len, v)) bad(n);
}
static uint64_t sp(int off, int dw, int ptrs) {
	return ((uint64_t)off << 2) | ((uint64_t)dw << 32) | ((uint64_t)ptrs << 48);
}
static uint64_t lp(int off, int es, int count) {
	return 1ull | ((uint64_t)off << 2) | ((uint64_t)es << 32) | ((uint64_t)count << 35);
}
static uint64_t fp(int id, int off, int dbl) {
	return (dbl ? 6ull : 2ull) | (uint64_t)off | ((uint64_t)id << 32);
}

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
	capn_init_malloc(&c); r = capn_root(&c);
	box = capn_new_struct(r.seg, 0, 1);
	inner = capn_new_struct(r.seg, 0, 1);
	iface = capn_new_interface(r.seg, 0, 0); iface.cap_idx = 4;
	capn_setp(inner, 0, iface); capn_setp(box, 0, inner);
	capn_setp(box, 0, nul());
	chk("cap", inner.data, 8, 0); capn_free(&c);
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
	chk("reject-body", s->data + 16, 8, 0xa5);
	chk("reject-next", s->data + 24, 8, 0x5a);
	if (s->data[8] != 8) bad("reject-tag");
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

int main(void) {
	struct_row(); data_row(); ptrlist_row(); composite_row();
	wire("far", far_fill, 32, 0, 0, 0, 24, 24);
	wire("double", dbl_fill, 40, 0, 0, 0, 32, 32);
	wire("padfar", pad_fill, 48, 1, 0, 0, 40, 40);
	cap_row(); self_row(); shared_row(); twice_row();
	wire("null-el", null_fill, 48, 0, 1, 16, 24, 40);
	wire("deep", deep_fill, 70 * 8, 0, 0, 63 * 8, 40, 68 * 8);
	reject_row();
	chain_row(64, "d64"); chain_row(65, "d65"); chain_row(70, "d70");
	limit_row(); el_row();
	short_row(0, 1, 1, "s1ptr");
	short_row(0, 1, 0, "s1data");
	short_row(8, 0, 1, "s0");
	excess_row(0, 1, "x0"); excess_row(8, 1, "x1");
	excess_row(0, 2, "n0"); excess_row(8, 2, "n1");
	member_row(); nullalloc_row();
	if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
	printf("zero overwrite ok\n");
	return 0;
}
