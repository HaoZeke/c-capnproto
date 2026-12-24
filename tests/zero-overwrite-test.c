/* Overwrite zeroes the old object, then copies. Bytes match the
 * Cap'n Proto C++ 1.4.0 oracle, except the rejected composite: the
 * reader refuses that list, so its body and neighbour stay. */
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
#include <errno.h>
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
static const char *row_name;
static sigjmp_buf row_jmp;
static volatile sig_atomic_t row_armed;

static void bad(const char *s) { fprintf(stderr, "fail %s\n", s); fails++; }

static void row_fault(int sig)
{
	(void) sig;
	if (row_armed)
		siglongjmp(row_jmp, 1);
	_exit(1);
}

static void arm_rows(void)
{
	static char stack[16 * 1024];
	stack_t ss;
	struct sigaction sa;

	ss.ss_sp = stack;
	ss.ss_size = sizeof stack;
	ss.ss_flags = 0;
	sigaltstack(&ss, NULL);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = row_fault;
	sa.sa_flags = SA_ONSTACK | SA_NODEFER;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
}

/* 1 when this row already reported a fault. */
static int row_enter(const char *name)
{
	row_name = name;
	if (sigsetjmp(row_jmp, 1)) {
		row_armed = 0;
		bad(name);
		return 1;
	}
	row_armed = 1;
	return 0;
}

static void row_leave(void)
{
	row_armed = 0;
}

/* Armed only around one capn_setp.
 * The first two allocations are the pointer stacks, 6336 bytes.
 * The clear then reserves one block: a sentinel, 16 frames, and a 64-slot table.
 * Those three calls are 7688 bytes. A longer path or a fuller table
 * allocates another block. If that later allocation fails, the clear
 * returns -1 and bytes already stored stay zero.
 * If one of the three reserve calls fails, nothing has been stored.
 * ASan and TSan call malloc while the runtime starts.
 * Those builds compile without the allocation count.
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
static void *(*real_calloc)(size_t, size_t);
static int malloc_arm, malloc_fail, malloc_calls, malloc_limit = 2;
static int malloc_trace, in_calloc, live_blocks, in_resolve;
static size_t malloc_bytes;
static void (*real_free)(void *);
static char resolve_buf[64];
static int resolve_used;

/* dlsym can call malloc and free before the real symbols are known. */
static void *resolve_hold(size_t n)
{
	if (!resolve_used && n <= sizeof resolve_buf) {
		resolve_used = 1;
		memset(resolve_buf, 0, sizeof resolve_buf);
		return resolve_buf;
	}
	return NULL;
}

static void resolve_syms(void)
{
	if (in_resolve)
		return;
	in_resolve = 1;
	if (!real_malloc)
		real_malloc = dlsym(RTLD_NEXT, "malloc");
	if (!real_free)
		real_free = dlsym(RTLD_NEXT, "free");
	if (!real_calloc)
		real_calloc = dlsym(RTLD_NEXT, "calloc");
	in_resolve = 0;
}

void *malloc(size_t n)
{
	void *p;

	if (!real_malloc) {
		resolve_syms();
		if (!real_malloc)
			return resolve_hold(n);
	}
	if (in_calloc)
		return real_malloc(n);
	if (malloc_arm) {
		malloc_calls++;
		if (malloc_trace)
			fprintf(stderr, "malloc %zu call %d\n", n, malloc_calls);
		if (malloc_fail && malloc_calls > malloc_limit)
			return NULL;
		p = real_malloc(n);
		if (p) {
			malloc_bytes += n;
			live_blocks++;
		}
		return p;
	}
	return real_malloc(n);
}
void free(void *p)
{
	if (p == resolve_buf) {
		resolve_used = 0;
		return;
	}
	if (!real_free) {
		resolve_syms();
		if (!real_free)
			return;
	}
	if (!p)
		return;
	if (malloc_arm)
		live_blocks--;
	real_free(p);
}
void *calloc(size_t a, size_t b)
{
	void *p;
	size_t n;

	if (!real_calloc) {
		resolve_syms();
		if (!real_calloc) {
			if (a && b > (size_t) -1 / a)
				return NULL;
			return resolve_hold(a * b);
		}
	}
	n = (b && a > (size_t) -1 / b) ? (size_t) -1 : a * b;
	if (malloc_arm) {
		malloc_calls++;
		if (malloc_trace)
			fprintf(stderr, "calloc %zu call %d\n", n, malloc_calls);
		if (malloc_fail && malloc_calls > malloc_limit)
			return NULL;
		in_calloc = 1;
		p = real_calloc(a, b);
		in_calloc = 0;
		if (p && n != (size_t) -1) {
			malloc_bytes += n;
			live_blocks++;
		}
		return p;
	}
	return real_calloc(a, b);
}

/* Pointer stacks plus one reserve block for the frames and the table. */
static int walk_heap_ok(void)
{
	if (under_vg())
		return 1;
	if (malloc_calls == 3 && malloc_bytes == 7688)
		return 1;
	if (malloc_calls > 3 && malloc_calls <= 64 && malloc_bytes > 7688)
		return 1;
	return 0;
}

/* 1 when the clear reserved its heap, or reserved and then grew. */
static int clear_alloc_ok(void)
{
	if (under_vg())
		return 1;
	if (walk_heap_ok())
		return 1;
	if (malloc_calls == 0 && malloc_bytes == 0)
		return 1;
	return 0;
}
#else
static int malloc_arm, malloc_fail, malloc_calls, malloc_limit = 2;
static size_t malloc_bytes;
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
	return ((uint64_t)off << 2) | ((uint64_t)dw << 32) | ((uint64_t)ptrs << 48);
}
static uint64_t lp(int off, int es, int count) {
	return 1ull | ((uint64_t)off << 2) | ((uint64_t)es << 32) | ((uint64_t)count << 35);
}
/* A negative offset must not sign-extend into the size fields. */
static uint64_t spu(int off, int dw, int ptrs) {
	return (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) dw << 32) | ((uint64_t) ptrs << 48);
}
static uint64_t lpu(int off, int es, int count) {
	return 1ull | (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) es << 32) | ((uint64_t) count << 35);
}
static uint64_t fp(int id, int off, int dbl) {
	return (dbl ? 6ull : 2ull) | (uint64_t)off | ((uint64_t)id << 32);
}

/* capn_setp may zero words and then return -1. Those words stay zero.
 * Callers that need a byte image compare it themselves.
 */
static int watch_setp(capn_ptr p, int off, capn_ptr tgt)
{
	return (capn_setp)(p, off, tgt);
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
	int rc;
	capn_init_malloc(&c); r = capn_root(&c);
	box = capn_new_struct(r.seg, 0, 1);
	inner = capn_new_struct(r.seg, 0, 1);
	iface = capn_new_interface(r.seg, 0, 0); iface.cap_idx = 4;
	capn_setp(inner, 0, iface); capn_setp(box, 0, inner);
	rc = capn_setp(box, 0, nul());
	/* A capability in range of the table is cleared. */
	if (rc != 0 || capn_flip64(*(uint64_t *) inner.data) != 0)
		bad("cap");
	capn_free(&c);
}

/* A capability in range of the table is cleared. */
static void cap_image(void)
{
	struct capn c;
	capn_ptr r, box, inner, iface;
	char *snap;
	size_t n;
	int rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	box = capn_new_struct(r.seg, 0, 1);
	inner = capn_new_struct(r.seg, 0, 1);
	iface = capn_new_interface(r.seg, 0, 0);
	iface.cap_idx = 4;
	capn_setp(inner, 0, iface);
	capn_setp(box, 0, inner);
	n = r.seg->len;
	snap = (char *) malloc(n);
	if (!snap) {
		bad("cap-image");
		capn_free(&c);
		return;
	}
	memcpy(snap, r.seg->data, n);
	rc = capn_setp(box, 0, nul());
	memset(snap + (box.data - r.seg->data), 0, 8);
	memset(snap + (inner.data - r.seg->data), 0, 8);
	if (rc != 0 || r.seg->len != n || memcmp(r.seg->data, snap, n))
		bad("cap-image");
	free(snap);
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
	struct capn_segment seg[16];
	char buf[16][16];
	int i;

	if (n < 1 || n > 16) {
		bad(name);
		return;
	}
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

/* The call returns 0. The first nclear words become zero.
 * The other filled words stay. The tail byte stays 0x5a.
 */
static void cleared_n(const char *name, void (*fill)(char *), int words,
		int nclear)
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
	memset(snap, 0, (size_t) nclear * 8u);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) (words + 1) * 8u);
	seg.len = (size_t) words * 8u;
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || memcmp(b, snap, (size_t) words * 8u))
		bad(name);
	if (!isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(snap);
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
	put_word(p + 32, spu(-4, 0, 1));
	put_word(p + 8, fp(0, 24, 0));
	put_word(p + 24, sp(1, 1, 0));
}
static void fill_back(char *p)
{
	put_word(p, sp(0, 2, 1));
	put_word(p + 24, spu(-3, 0, 1));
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
	put_word(p + 16, spu(-2, 0, 1));
	put_word(p + 8, sp(1, 1, 0));
}
static void fill_s12(char *p)
{
	put_word(p, sp(0, 2, 1));
	put_word(p + 24, spu(-3, 0, 1));
	put_word(p + 8, sp(2, 1, 0));
}
static void fill_order(char *p, int n)
{
	put_word(p, sp(0, n, 1));
	put_word(p + (n + 1) * 8, fp(0, 8, 0));
	put_word(p + 8, spu(n, 1, 0));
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
	put_word(p + 40, spu(-4, 0, 1));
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

		put_word(p + pw * 8, spu(tw - pw - 1, 1, 0));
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
	{
		char saved[64];

		memcpy(saved, b, 64);
		capn_init_malloc(&c);
		attach(&c, &seg, b, 64);
		/* The landing's struct runs past the segment.
		 * 1.4.0 faults before a store.
		 */
		if (capn_setp(capn_root(&c), 0, nul()) == 0 ||
		    memcmp(b, saved, 64))
			bad(name);
	}
	(void) i;
	capn_free(&c);
	free(b);
}

/* A data body that starts in the segment and runs past it.
 * The clear returns -1 and leaves every byte.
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
	{
		char saved[64];

		memcpy(saved, b, 64);
		/* The data body starts in the segment and runs past it.
		 * 1.4.0 faults before a store.
		 */
		if (capn_setp(capn_root(&c), 0, nul()) == 0 ||
		    memcmp(b, saved, 64))
			bad(name);
	}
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

/* The pointer word is overwritten. A refused composite body stays. */
static void kept_body(const char *name, void (*fill)(char *), int words)
{
	struct capn c;
	struct capn_segment seg;
	char *b = (char *) malloc((size_t) (words + 1) * 8u);
	char *snap;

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
	if (capn_setp(capn_root(&c), 0, nul()))
		bad(name);
	else if (get_word(b) != 0 ||
		 memcmp(b + 8, snap + 8, (size_t) (words - 1) * 8u) ||
		 !isa(b + words * 8, 8, 0x5a))
		bad(name);
	capn_free(&c);
	free(snap);
	free(b);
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
	/* The reader refuses these composites, so the body stays.
	 * Only the pointer word is overwritten.
	 */
	kept_body("comp-canary", fill_ccan, 6);
	kept_body("comp-short-ptr", fill_cptr, 8);
	image_row("comp-cross", fill_cross, 8, cross_live, 1);
	image_row("dfar-ov", fill_dfar, 8, dfar_live, 3);
	/* sp(0, 20, 0) on eight words ends at a guard. 1.4.0 faults
	 * before a store, so every byte stays. The double far does too.
	 */
	image_fail("past-struct", fill_past_st, 8);
	image_fail("past-dfar", fill_past_df, 8);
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
	far_cycle(10, "fc10");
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

/* A side chain of 48 clears inside the two heap blocks. */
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
		malloc_limit = 3;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
	malloc_limit = 2;
#endif
	off = 0;
	for (sg = c.seglist; sg; sg = sg->next) {
		if (memcmp(snap + off, sg->data, sg->len))
			same = 0;
		off += sg->len;
	}
	/* Limit 3 misses the first table growth. No byte is stored.
	 * Sanitizers compile the limit out, so the clear finishes.
	 */
#if ZERO_ASAN
	(void) same;
	if (rc)
		bad("grow-fail");
#else
	if (under_vg()) {
		if (rc)
			bad("grow-fail");
	} else if (rc != -1 || !same)
		bad("grow-fail");
#endif
	free(snap);
	capn_free(&c);
}

/* 200 list elements stay on one list frame.
 * The clear adds no further block.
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
	if (!under_vg() && (rc || !clear_alloc_ok()))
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
	if (!under_vg() && (rc || !clear_alloc_ok()))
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
	/* C++ 1.4.0 zeros the struct body word and then throws. */
	if (get_word(b) != 0x0000001700000001ull ||
	    get_word(b + 8) != 0x0001000000000008ull ||
	    get_word(b + 16) != 0x0000000100000004ull ||
	    get_word(b + 24) != 0x0000000f00000005ull ||
	    get_word(b + 32) != 0 ||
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
	/* The body starts inside the segment and runs past it.
	 * The clear returns -1 and leaves every word.
	 */
	{
		char saved[24 * 8];

		memcpy(saved, b, sizeof saved);
		if (capn_setp(capn_root(&c), 0, nul()) == 0 ||
		    memcmp(b, saved, sizeof saved))
			bad("pref24");
	}
	for (i = 0; i < 24; i++) {
		if (i == 0)
			continue;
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
 * The two heap blocks are allocated before any store.
 * A limit below 2 fails the second block.
 * The call returns -1 and every byte stays.
 * A limit of 2 or more clears the chain.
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
	/* Limits 0 and 2 miss a pointer stack or the reserve block.
	 * Limit 3 misses the first table growth.
	 * The clear returns -1 and the snapshot stays.
	 */
	if (rc != -1 || !same)
		bad(name);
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
		/* The reserve fails before a store at every depth. */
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
	put_word(p + 13 * 8, spu(-4, 1, 0));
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
	{
		char *snap = (char *) malloc((size_t) bytes);

		if (!snap) {
			bad(name);
			free(b);
			return;
		}
		memcpy(snap, b, (size_t) bytes);
		capn_init_malloc(&c);
		attach(&c, &seg, b, (size_t) bytes);
		seg.len = (size_t) bytes;
		rc = capn_setp(capn_root(&c), 0, nul());
		/* The child pointer section runs past the segment.
		 * 1.4.0 faults before a store, so every byte stays.
		 */
		if (!rc || memcmp(b, snap, (size_t) bytes) != 0)
			bad(name);
		free(snap);
	}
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
 * The clear uses the two heap blocks.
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
	/* Limit 2 misses the frame chunk. The leaf stays 0xa5.
	 * Sanitizers compile the limit out, so the clear finishes.
	 */
#if ZERO_ASAN
	(void) same;
	(void) leafp;
	if (rc)
		bad("grow-slot");
#else
	if (under_vg()) {
		if (rc)
			bad("grow-slot");
	} else if (rc != -1 || (leafp && (unsigned char) leafp[0] != 0xa5))
		bad("grow-slot");
	if (!under_vg() && !same)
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
 * ms > 0 runs the clear in a child.
 * The child fails when the clear exceeds that many milliseconds.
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
			    (!ZERO_ASAN && us > (long long) ms * 1000ll))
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
 * The clear uses the two heap blocks.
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
	malloc_limit = 2;
#endif
	/* Limit 2 misses the reserve block. Byte 1600 stays 0xa5.
	 * Sanitizers compile the limit out, so the clear finishes.
	 */
#if ZERO_ASAN
	if (rc)
		bad("list40");
#else
	if (under_vg()) {
		if (rc)
			bad("list40");
	} else if (rc != -1 || (unsigned char) b[1600] != 0xa5 ||
		   memcmp(snap, b, n))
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
	if (!under_vg() && !walk_heap_ok())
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
	/* C++ 1.4.0 zeros the leaf data word, then throws on the far. */
	if (rc != -1 || get_word(b + 32) != 0 || !isa(b + 48, 8, 0x5a))
		bad("missseg");
	{
		int i;

		for (i = 0; i < 6; i++) {
			if (i == 4)
				continue;
			if (get_word(b + (size_t) i * 8u) !=
			    get_word(snap + (size_t) i * 8u))
				bad("missseg");
		}
	}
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

/* A body that starts before the segment returns -1 and writes nothing.
 */
static void preseg_row(const char *name, uint64_t word)
{
	struct capn c;
	struct capn_segment seg;
	char *raw = (char *) malloc(48);
	char img[48];
	int rc;

	if (!raw) {
		bad(name);
		return;
	}
	memset(raw, 0x5a, 48);
	memset(raw + 8, 0xa5, 32);
	put_word(raw + 8, word);
	memcpy(img, raw, 48);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, 32);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc == 0 || memcmp(raw, img, 48))
		bad(name);
	capn_free(&c);
	free(raw);
}

/* A body that starts before the segment returns -1 at every length.
 */
static void preseg_len_row(const char *name, uint64_t word, size_t len,
		int want)
{
	struct capn c;
	struct capn_segment seg;
	char *raw, *img;
	int rc;

	raw = (char *) malloc(len + 16);
	img = (char *) malloc(len + 16);
	if (!raw || !img) {
		bad(name);
		free(raw);
		free(img);
		return;
	}
	memset(raw, 0x5a, len + 16);
	memset(raw + 8, 0xa5, len);
	put_word(raw + 8, word);
	memcpy(img, raw, len + 16);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, len);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc != want)
		bad(name);
	if (want < 0) {
		if (memcmp(raw, img, len + 16))
			bad(name);
	} else if (!isa(raw, 8, 0x5a) || get_word(raw + 8)) {
		bad(name);
	}
	capn_free(&c);
	free(raw);
	free(img);
}

/* Three structs of 40 pointers.
 * The clear stays in the two heap blocks.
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
	if (!under_vg() && (rc || !walk_heap_ok()))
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
 * The call returns -1 and leaves every byte.
 */
static void preptr_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *raw = (char *) malloc(56);
	char img[56];
	int rc;

	if (!raw) {
		bad("preptr");
		return;
	}
	memset(raw, 0x5a, 56);
	put_word(raw + 8, spu(-2, 3, 1));
	put_word(raw + 16, 0x11);
	put_word(raw + 24, sp(0, 1, 0));
	put_word(raw + 32, 0x99);
	put_word(raw + 40, 0xa5a5a5a5a5a5a5a5ull);
	memcpy(img, raw, 56);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, 40);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc == 0 || memcmp(raw, img, 56))
		bad("preptr");
	capn_free(&c);
	free(raw);
}

/* Four data words and one pointer, body starting one word early.
 * The call returns -1 and leaves every byte.
 */
static void pre4_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *raw = (char *) malloc(40);
	char img[40];
	int rc;

	if (!raw) {
		bad("pre4");
		return;
	}
	memset(raw, 0x5a, 40);
	memset(raw + 8, 0xa5, 24);
	put_word(raw + 8, spu(-2, 4, 1));
	put_word(raw + 32, 0);
	memcpy(img, raw, 40);
	capn_init_malloc(&c);
	attach(&c, &seg, raw + 8, 32);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc == 0 || memcmp(raw, img, 40))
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
	/* The 16-byte pad does not fit. Develop clears the far word. */
	if (rc || get_word(b) || get_word(b + 8) != pad)
		bad(name);
	capn_free(&c);
}

/* One intermediate one-pointer struct, then one data word.
 * A short fan stays in the two heap blocks.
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
		if (!under_vg() && (rc || !clear_alloc_ok()))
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

struct segshot {
	int n;
	struct capn_segment *sg[64];
	size_t len[64];
	size_t cap[64];
};

static int seg_take(struct capn *c, struct segshot *o)
{
	struct capn_segment *s;

	o->n = 0;
	for (s = c->seglist; s; s = s->next) {
		if (o->n == 64)
			return -1;
		o->sg[o->n] = s;
		o->len[o->n] = s->len;
		o->cap[o->n] = s->cap;
		o->n++;
	}
	return 0;
}

static int seg_meta(struct capn *c, const struct segshot *o)
{
	struct capn_segment *s;
	int i = 0;

	for (s = c->seglist; s; s = s->next) {
		if (i >= o->n || s != o->sg[i] || s->len != o->len[i] ||
		    s->cap != o->cap[i])
			return 0;
		i++;
	}
	return i == o->n;
}

/* A changed byte of a failed clear is zero. The stop is deterministic. */
static int changed_are_zero(struct capn *c, const char *snap, size_t nb)
{
	struct capn_segment *sg;
	size_t off = 0, j;

	for (sg = c->seglist; sg; sg = sg->next) {
		if (off + sg->len > nb)
			return 0;
		for (j = 0; j < sg->len; j++) {
			unsigned char g = (unsigned char) sg->data[j];

			if (g != (unsigned char) snap[off + j] && g != 0)
				return 0;
		}
		off += sg->len;
	}
	return off == nb;
}

/* Calls 1..3 are the pointer stacks and the one reserve block.
 * Those fail before a store. A later failure returns -1 and
 * the bytes already stored are zero.
 */
static int fault_stop_ok(struct capn *c, const char *snap, size_t nb,
		int rc, int nth, const struct segshot *shot)
{
	if (rc != -1 || !seg_meta(c, shot))
		return 0;
	if (nth <= 3 || snap_same(c, snap, nb))
		return snap_same(c, snap, nb);
	return changed_are_zero(c, snap, nb);
}

/* Fail the Nth malloc for every N a successful clear allocates.
 * The marked byte is zero after that success.
 * Calls 1..3 leave the image unchanged.
 * A later failure leaves the partial image of zeros stored so far.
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
#else
	malloc_calls = 0;
	malloc_bytes = 0;
	malloc_fail = 0;
	malloc_arm = 1;
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
	malloc_arm = 0;
#if !ZERO_ASAN
	m = under_vg() ? 0 : malloc_calls;
#else
	m = malloc_calls;
#endif
	if (rc || *mark)
		bad(name);
	capn_free(&c);
#if !ZERO_ASAN
	if (under_vg())
		return;
#endif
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
		{
			struct segshot shot;

			if (seg_take(&c, &shot)) {
				bad(name);
				malloc_arm = 0;
				free(snap);
				capn_free(&c);
				return;
			}
			rc = capn_setp(capn_root(&c), 0, nul());
			malloc_arm = 0;
			malloc_fail = 0;
			if (!fault_stop_ok(&c, snap, nb, rc, i, &shot))
				bad(name);
			else if (i > 3 && !snap_same(&c, snap, nb)) {
				char *got = (char *) malloc(nb ? nb : 1);
				int rc2;

				if (!got || snap_fill(&c, got, nb)) {
					bad(name);
				} else {
					capn_free(&c);
					memset(&c, 0, sizeof c);
					mark = NULL;
					malloc_arm = 0;
					malloc_fail = 0;
					if (build(&c, &mark))
						bad(name);
					else {
						malloc_calls = 0;
						malloc_bytes = 0;
						malloc_limit = i - 1;
						malloc_fail = 1;
						malloc_arm = 1;
						rc2 = capn_setp(capn_root(&c), 0,
								nul());
						if (rc2 != -1 ||
						    !snap_same(&c, got, nb))
							bad(name);
					}
				}
				malloc_arm = 0;
				malloc_fail = 0;
				free(got);
			}
		}
		free(snap);
		capn_free(&c);
	}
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

/* Slot 0 is an 8-byte leaf.
 * Slot 1 is a composite chain of two links.
 * Failing any allocation of the clear leaves that leaf.
 */
static int build_comp2(struct capn *c, unsigned char **mark)
{
	capn_ptr r, top, leaf, cur;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	top = capn_new_struct(r.seg, 0, 2);
	leaf = capn_new_struct(r.seg, 8, 0);
	if (!top.data || !leaf.data)
		return -1;
	memset(leaf.data, 0xa5, 8);
	*mark = (unsigned char *) leaf.data;
	if (capn_setp(top, 0, leaf) || capn_setp(r, 0, top))
		return -1;
	cur = top;
	for (i = 0; i < 2; i++) {
		capn_ptr nxt = capn_new_struct_list(r.seg, 1, 0, 1);
		capn_ptr el;

		if (!nxt.data)
			return -1;
		if (i == 0) {
			if (capn_setp(cur, 1, nxt))
				return -1;
		} else {
			el = capn_getp(cur, 0, 0);
			if (!el.data || capn_setp(el, 0, nxt))
				return -1;
		}
		cur = nxt;
	}
	return 0;
}

/* A composite leaf of one 8-byte word.
 * take stores that word as the byte the failed clear must keep.
 */
static capn_ptr oom_leaf(struct capn_segment *seg, unsigned char **mark,
		int take)
{
	capn_ptr list = capn_new_struct_list(seg, 1, 8, 0);
	capn_ptr el = capn_getp(list, 0, 0);

	if (!list.data || !el.data)
		return list;
	memset(el.data, 0xa5, 8);
	if (take)
		*mark = (unsigned char *) el.data;
	return list;
}

/* kind 0 puts the side composite in slot 0 and the chain in slot 1.
 * kind 1 reverses those slots.
 * kind 2 points both slots at the chain.
 * kind 3 puts the side in element 0 and the chain in element 1.
 * kind 4 and 5 are a side whose word count is 4, then 3.
 * Even kinds put that side in slot 0.
 */
static capn_ptr oom_fat(struct capn_segment *seg, unsigned char **mark,
		int take, int bytes)
{
	capn_ptr list = capn_new_struct_list(seg, 1, bytes, 0);
	capn_ptr el = capn_getp(list, 0, 0);

	if (!list.data || !el.data)
		return list;
	memset(el.data, 0xa5, (size_t) bytes);
	if (take)
		*mark = (unsigned char *) el.data;
	return list;
}

static int oom_wide(struct capn *c, unsigned char **mark, int kind,
		int bytes, capn_ptr *head)
{
	capn_ptr r, next;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	next = oom_fat(r.seg, mark, 0, bytes);
	if (!next.data)
		return -1;
	for (i = 0; i < 16; i++) {
		capn_ptr list, el, side;
		int take = i + 1 == 16;

		list = capn_new_struct_list(r.seg, 1, 0, 2);
		side = oom_fat(r.seg, mark, take, bytes);
		if (!list.data || !side.data)
			return -1;
		el = capn_getp(list, 0, 0);
		if (kind & 1) {
			if (capn_setp(el, 0, next) || capn_setp(el, 1, side))
				return -1;
		} else if (capn_setp(el, 0, side) || capn_setp(el, 1, next)) {
			return -1;
		}
		next = list;
	}
	*head = next;
	return 0;
}
static int oom_chain(struct capn *c, unsigned char **mark, int kind,
		capn_ptr *head)
{
	capn_ptr r, next;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	next = oom_leaf(r.seg, mark, kind == 2);
	if (!next.data)
		return -1;
	for (i = 0; i < 16; i++) {
		capn_ptr list, el, side;
		int take = kind != 2 && i + 1 == 16;

		if (kind == 3)
			list = capn_new_struct_list(r.seg, 2, 0, 1);
		else
			list = capn_new_struct_list(r.seg, 1, 0, 2);
		side = oom_leaf(r.seg, mark, take);
		if (!list.data || !side.data)
			return -1;
		if (kind == 3) {
			if (capn_setp(capn_getp(list, 0, 0), 0, side) ||
			    capn_setp(capn_getp(list, 1, 0), 0, next))
				return -1;
		} else if (kind == 2) {
			el = capn_getp(list, 0, 0);
			if (capn_setp(el, 0, next) || capn_setp(el, 1, next))
				return -1;
		} else if (kind == 1) {
			el = capn_getp(list, 0, 0);
			if (capn_setp(el, 0, next) || capn_setp(el, 1, side))
				return -1;
		} else {
			el = capn_getp(list, 0, 0);
			if (capn_setp(el, 0, side) || capn_setp(el, 1, next))
				return -1;
		}
		next = list;
	}
	*head = next;
	return 0;
}

static int build_side0q(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_chain(c, mark, 0, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_side1q(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_chain(c, mark, 1, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_bothq(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_chain(c, mark, 2, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_elchainq(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_chain(c, mark, 3, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_long0q(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_wide(c, mark, 0, 24, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_long1q(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_wide(c, mark, 1, 24, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_eq0q(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_wide(c, mark, 0, 16, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_eq1q(struct capn *c, unsigned char **mark)
{
	capn_ptr head;

	if (oom_wide(c, mark, 1, 16, &head))
		return -1;
	return capn_setp(capn_root(c), 0, head);
}

static int build_struct2q(struct capn *c, unsigned char **mark)
{
	capn_ptr head, st, side;

	if (oom_chain(c, mark, 1, &head))
		return -1;
	st = capn_new_struct(capn_root(c).seg, 0, 2);
	side = oom_leaf(capn_root(c).seg, mark, 1);
	if (!st.data || !side.data)
		return -1;
	if (capn_setp(st, 0, side) || capn_setp(st, 1, head))
		return -1;
	return capn_setp(capn_root(c), 0, st);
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

/* Depth 34 stays in the two heap blocks. A longer path may grow. */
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
	if (!under_vg() && rc)
		bad(name);
	else if (!under_vg() && !walk_heap_ok())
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
	if (!under_vg() && (rc || !clear_alloc_ok()))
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

	in[0] = fp(0, 32, 1);
	in[1] = 0x1111111111111111ull;
	in[2] = 0x2222222222222222ull;
	in[3] = 0x3333333333333333ull;
	in[4] = 0;
	in[5] = sp(0, 4, 0);
	in[6] = 0x6666666666666666ull;
	exp[0] = 0;
	exp[1] = in[1];
	exp[2] = in[2];
	exp[3] = in[3];
	exp[4] = 0;
	exp[5] = 0;
	exp[6] = in[6];
	words_row("nullfar", in, exp, 7, 0);

	for (k = 0; k < 4; k++) {
		char name[16];

		in[0] = fp(0, 8, 1);
		in[1] = 0x20u + (uint64_t) k;
		in[2] = tag;
		in[3] = 0x11;
		in[4] = a5;
		in[5] = b6;
		sprintf(name, "kind%d", k);
		exp[3] = 0x11;
		exp[5] = b6;
		exp[0] = exp[1] = exp[2] = 0;
		if (k == 2) {
			/* A far landing clears the one data word too. */
			exp[4] = 0;
		} else {
			/* A landing that is not a far pointer clears the pad
			 * and the root. The data word stays.
			 */
			exp[4] = a5;
		}
		words_row(name, in, exp, 6, 0);
	}
	in[0] = fp(0, 8, 1);
	in[1] = 0x20;
	exp[0] = 0;
	exp[1] = in[1];
	words_row("kind0-16", in, exp, 2, 0);
	in[0] = fp(0, 8, 1);
	in[1] = 0x43;
	in[2] = tag;
	exp[0] = exp[1] = exp[2] = 0;
	words_row("pad43-24", in, exp, 3, 0);
	in[3] = a5;
	exp[3] = a5;
	words_row("pad43", in, exp, 4, 0);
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
		/* Develop clears the root, both pointer words, and word 8.
		 * 1.4.0 throws after clearing word 8.
		 */
		e[0] = e[1] = e[2] = e[8] = 0;
		words_row("nest-kind0", n, e, 9, 0);
		n[0] = lp(0, 6, 2);
		e[0] = 0;
		words_row("list-kind0", n, e, 9, 0);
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
	{
		uint64_t e[7];
		int i;

		for (i = 0; i < 7; i++)
			e[i] = in[i];
		/* C++ 1.4.0 zeros this data word, then throws. */
		e[3] = 0;
		words_row("part43", in, e, 7, -1);
	}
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
	if (rc || !clear_alloc_ok())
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

static int build_side40(struct capn *c, unsigned char **mark)
{
	capn_ptr r, cur;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	cur = capn_new_struct(r.seg, 0, 2);
	if (!cur.data || capn_setp(r, 0, cur))
		return -1;
	*mark = NULL;
	for (i = 0; i < 40; i++) {
		capn_ptr mid = capn_new_struct(cur.seg, 0, 1);
		capn_ptr leaf = capn_new_struct(cur.seg, 8, 0);
		capn_ptr nxt;

		memset(&nxt, 0, sizeof nxt);
		if (i + 1 < 40)
			nxt = capn_new_struct(cur.seg, 0, 2);
		if (!mid.data || !leaf.data || (i + 1 < 40 && !nxt.data))
			return -1;
		if (capn_setp(mid, 0, leaf) || capn_setp(cur, 1, mid))
			return -1;
		if (capn_setp(cur, 0, i + 1 < 40 ? nxt : leaf))
			return -1;
		memset(leaf.data, 0xa5, 8);
		if (!*mark)
			*mark = (unsigned char *) leaf.data;
		cur = nxt;
	}
	return 0;
}

static void fault_kind(const char *name, int kind, int n);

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
	cleared_n("dfar24", fill_dfar24, 3, 3);
	cleared_n("dfar24a5", fill_dfar24a5, 3, 3);
	cleared_n("dfar32", fill_dfar32, 4, 3);
	same_row("other", fill_other, 4);
	same_row("other-list", fill_other_list, 2);
	same_row("other-far", fill_other_far, 2);
	fault_one("deep40", build_deep40);
	fault_one("wide3f", build_wide3);
	fault_one("twopf", build_twop1000);
	fault_one("p9f", build_p9);
	fault_one("plleaf", build_plleaf);
	fault_one("side40", build_side40);
	fault_one("comp2", build_comp2);
	fault_one("side0q", build_side0q);
	fault_one("side1q", build_side1q);
	fault_one("bothq", build_bothq);
	fault_one("elchainq", build_elchainq);
	fault_one("struct2q", build_struct2q);
	fault_one("long0q", build_long0q);
	fault_one("long1q", build_long1q);
	fault_one("eq0q", build_eq0q);
	fault_one("eq1q", build_eq1q);
	fault_kind("schainq", 9, 8);
	fault_kind("altq", 10, 8);
	fault_kind("saltq", 11, 8);
	fault_kind("sstruct0q", 12, 8);
	fault_kind("sstruct1q", 13, 8);
	fault_kind("inestq", 14, 8);
	fault_kind("text0q", 15, 8);
	fault_kind("comp0q", 16, 8);
	fault_kind("nest0q", 17, 8);
	fault_kind("text1q", 18, 8);
	fault_kind("comp1q", 19, 8);
	fault_kind("nest1q", 20, 8);
	fault_kind("alttextq", 21, 8);
	fault_kind("lastq", 22, 8);
	fault_kind("plistq", 23, 8);
	fault_kind("clistq", 24, 8);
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
	preseg_len_row("pre-len-24", 0x00000004fffffff8ull, 24, -1);
	preseg_len_row("pre-len-32", 0x00000004fffffff8ull, 32, -1);
	preseg_len_row("pre-len-40", 0x00000004fffffff8ull, 40, -1);
	preseg_len_row("pre-len-4088", 0x00000004fffffff8ull, 4088, -1);
	preseg_len_row("pre-len-4104", 0x00000004fffffff8ull, 4104, -1);
	preseg_len_row("pre-len-4096", 0x00000004fffffff8ull, 4096, -1);
	preseg_len_row("pre-len-8184", 0x00000004fffffff8ull, 8184, -1);
	preseg_len_row("pre-len-8200", 0x00000004fffffff8ull, 8200, -1);
	preseg_len_row("pre-len-8192", 0x00000004fffffff8ull, 8192, -1);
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
	{
		uint64_t z[1] = {0};
		words_row("cap0", in, z, 1, 0);
		in[0] = 0x100000003ull;
		words_row("capidx", in, z, 1, 0);
	}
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
	{
		uint64_t e[4];
		int i;

		for (i = 0; i < 4; i++)
			e[i] = in[i];
		/* A capability in range of the table is cleared. */
		for (i = 0; i < 4; i++)
			e[i] = 0;
		words_row("cap-struct", in, e, 4, 0);
		in[0] = lp(0, 6, 2);
		words_row("cap-list", in, e, 4, 0);
	}
	in[0] = fp(0, 8, 0);
	in[1] = 3;
	{
		uint64_t z[2] = {0, 0};
		words_row("cap-far", in, z, 2, 0);
	}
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
	{
		uint64_t z[2] = {0, 0};
		words_row("cap-slot", in, z, 2, 0);
		in[0] = lp(0, 6, 1);
		in[1] = 3;
		words_row("cap-list1", in, z, 2, 0);
	}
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
		/* C++ 1.4.0 zeros this word, then throws. */
		exp[4] = 0;
		words_row("comp-struct", in, exp, 6, -1);
	}
	abi_row();
}

static void partial_mid_row(void);

/* List(UInt64) of 2^28 elements is 2^31 bytes. 1.4.0 copies it.
 * Develop copies it. The byte size does not fit in a signed int.
 */
static void big_u64_row(void)
{
#if ZERO_ASAN
	return;
#else
	struct capn src, dst;
	struct capn_segment *ss, *d1;
	capn_list64 lst;
	int rc;

	if (under_vg())
		return;
	capn_init_malloc(&src);
	capn_init_malloc(&dst);
	ss = capn_root(&src).seg;
	lst = capn_new_list64(ss, 268435456);
	if (!lst.p.data) {
		bad("big-u64");
		capn_free(&src);
		capn_free(&dst);
		return;
	}
	if (capn_set64(lst, 0, 0x5a))
		bad("big-u64");
	rc = capn_setp(capn_root(&dst), 0, lst.p);
	d1 = dst.seglist ? dst.seglist->next : NULL;
	if (rc || !d1 || d1->len != 2147483656u ||
	    (unsigned char) d1->data[8] != 0x5a)
		bad("big-u64");
	capn_free(&src);
	capn_free(&dst);
#endif
}

static void prefix_rows(void)
{
	uint64_t pin[3];

	/* The 16-byte pad starts inside the segment and runs past
	 * the end. Develop clears the far word and leaves the rest.
	 */
	{
		uint64_t in[2], exp[2];

		in[0] = fp(0, 8, 1);
		in[1] = 0x02;
		exp[0] = 0;
		exp[1] = in[1];
		words_row("dfar-short", in, exp, 2, 0);
	}
	cleared_n("list10", fill_list10, 4, 1);
	cleared_n("byte100", fill_byte100, 4, 1);
	cleared_n("raw82", fill_raw82, 2, 1);
	cleared_n("byte9", fill_byte9, 2, 1);
	cleared_n("bit80", fill_bit80, 2, 1);
	cleared_n("two8", fill_two8, 2, 1);
	cleared_n("four6", fill_four6, 2, 1);
	cleared_n("eight4", fill_eight4, 2, 1);
	pin[0] = lp(0, 6, 4);
	pin[1] = sp(0, 1, 0);
	pin[2] = 0xa5a5a5a5a5a5a5a5ull;
	words_row("ptr4", pin, pin, 3, -1);
	cleared_n("dfar-list", fill_dfar_list, 4, 3);
	{
		uint64_t in[4], exp[4];

		/* The far pad sits outside the segment. Develop clears
		 * the struct word and leaves the far word. 1.4.0 clears
		 * both. This pin follows develop.
		 */
		in[0] = sp(0, 0, 1);
		in[1] = fp(0, 64, 0);
		exp[0] = 0;
		exp[1] = in[1];
		words_row("sfar-oob", in, exp, 2, 0);
		/* The first slot empties the parent tag. The later
		 * slot is still walked, and its body is cleared.
		 * The emptied tag leaves the pointer words.
		 */
		in[0] = sp(0, 0, 2);
		in[1] = spu(-2, 1, 0);
		in[2] = sp(0, 1, 0);
		in[3] = 0xabcdefabcdefabcdull;
		exp[0] = 0;
		exp[1] = in[1];
		exp[2] = in[2];
		exp[3] = 0;
		words_row("tag-emptied", in, exp, 4, 0);
		/* The later slot is a cycle back to that slot.
		 * The overwrite fails.
		 */
		in[2] = spu(-1, 0, 1);
		in[3] = 0xabcdefabcdefabcdull;
		exp[0] = 0;
		exp[1] = in[1];
		exp[2] = in[2];
		exp[3] = in[3];
		words_row("tag-emptied-cycle", in, exp, 4, -1);
		/* A one-pointer struct whose only slot is a composite
		 * list whose tag overruns the list. Develop clears the
		 * struct word and leaves the slot and the tag. 1.4.0
		 * returns and clears the slot and the tag. This pin
		 * follows develop.
		 */
		{
			uint64_t cin[8], cexp[8];
			int i;

			for (i = 0; i < 8; i++)
				cin[i] = 0;
			cin[0] = sp(0, 0, 1);
			cin[1] = lp(0, 7, 1);
			cin[2] = (2ull << 2) | (1ull << 32);
			cexp[0] = 0;
			cexp[1] = cin[1];
			cexp[2] = cin[2];
			for (i = 3; i < 8; i++)
				cexp[i] = 0;
			words_row("one-comp", cin, cexp, 8, 0);
		}
		/* Two pointers. The first is a far whose pad is past
		 * the end. The second struct is walked and cleared.
		 */
		in[0] = sp(0, 0, 2);
		in[1] = fp(0, 64, 0);
		in[2] = sp(0, 1, 0);
		in[3] = 0xaaaaaaaaaaaaaaaaull;
		exp[0] = 0;
		exp[1] = 0;
		exp[2] = 0;
		exp[3] = 0;
		words_row("twofar", in, exp, 4, 0);
		in[1] = fp(0, 64, 1);
		words_row("twofar-d", in, exp, 4, 0);
		in[0] = fp(0, 64, 0);
		in[1] = 0x2222222222222222ull;
		exp[0] = 0;
		exp[1] = in[1];
		words_row("rootfar", in, exp, 2, 0);
		in[0] = lp(0, 7, 2);
		in[1] = sp(1, 0, 1);
		in[2] = fp(0, 64, 0);
		in[3] = 0x3333333333333333ull;
		exp[0] = 0;
		exp[1] = 0;
		exp[2] = 0;
		exp[3] = in[3];
		words_row("compfar", in, exp, 4, 0);
		in[2] = fp(0, 64, 1);
		exp[2] = 0;
		words_row("compfar-d", in, exp, 4, 0);
	}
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
	partial_mid_row();
}

/* A capability in range of the table is cleared with the body.
 * The gap between the two leaves stays.
 * tests/cpp14-partial.cc is the probe.
 */
static void partial_mid_row(void)
{
	const uint64_t one1 = 0x1111111111111111ull;
	const uint64_t gap = 0xaaaaaaaaaaaaaaaaull;
	const uint64_t two2 = 0x2222222222222222ull;
	uint64_t in[7], exp[7];
	int i;

	in[0] = sp(0, 0, 3);
	in[1] = sp(2, 1, 0);
	in[2] = 3;
	in[3] = sp(2, 1, 0);
	in[4] = one1;
	in[5] = gap;
	in[6] = two2;
	for (i = 0; i < 7; i++)
		exp[i] = 0;
	/* The word between the two leaves belongs to neither body. */
	exp[5] = gap;
	words_row("partial-mid3", in, exp, 7, 0);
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

static __thread sigjmp_buf step_jmp;
static __thread volatile sig_atomic_t step_armed;

static void step_alarm(int sig)
{
	(void) sig;
	if (step_armed)
		siglongjmp(step_jmp, 1);
}

/* A walk that never returns is a failed clear.
 * The caller still sees the bytes that were stored.
 */
static int setp_segs(char **segs, const int *lens, int nseg)
{
	struct capn c;
	struct capn_segment seg[2];
	struct sigaction sa, old;
	int i, rc;

	capn_init_malloc(&c);
	for (i = 0; i < nseg; i++) {
		memset(&seg[i], 0, sizeof seg[i]);
		seg[i].data = segs[i];
		seg[i].len = (size_t) lens[i];
		seg[i].cap = (size_t) lens[i];
		capn_append_segment(&c, &seg[i]);
	}
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = step_alarm;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGALRM, &sa, &old);
	if (sigsetjmp(step_jmp, 1)) {
		step_armed = 0;
		alarm(0);
		sigaction(SIGALRM, &old, NULL);
		capn_free(&c);
		return -1;
	}
	step_armed = 1;
	alarm(2);
	rc = capn_setp(capn_root(&c), 0, nul());
	alarm(0);
	step_armed = 0;
	capn_free(&c);
	sigaction(SIGALRM, &old, NULL);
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
	put_word(b + (n - 1) * 8, spu(-n, 0, 1));
	segs[0] = b;
	lens[0] = n * 8;
	rc = setp_segs(segs, lens, 1);
	/* 1.4.0 faults on the cycle and stores nothing. */
	if (rc == 0 || get_word(b + n * 8) != 0x5a5a5a5a5a5a5a5aull)
		bad(name);
	for (i = 0; i < n - 1; i++) {
		if (get_word(b + i * 8) != sp(0, 0, 1))
			bad(name);
	}
	if (get_word(b + (n - 1) * 8) != spu(-n, 0, 1))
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
	put_word(b + 8, spu(el, 0, 1));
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
	    get_word(b + 8) != spu(el, 0, 1) ||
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
		0, 0x0000000100000004ull,
		0xa5a5a5a5a5a5a5a5ull, 0x5a5a5a5a5a5a5a5aull
	};
	static const uint64_t other_out[] = {
		0, 0x0001000000000004ull, 0x43ull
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
	page_words("other-el", other_in, 3, 24, 0, other_out);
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
	{
		char snap[24];

		memcpy(snap, b, sizeof b);
		/* The back edge is a cycle. 1.4.0 faults and stores nothing. */
		if (!segs_ok(segs, lens, 1) || memcmp(b, snap, sizeof b))
			bad("data-cyc");
	}
	for (dw = 0; dw <= 3; dw++) {
		for (ptrs = 1; ptrs <= 5; ptrs++) {
			int n = 1 + dw + ptrs;
			int back = -(dw + 2);
			int i, rc;
			char *buf = (char *) calloc((size_t) n, 8);
			char *snap;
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
				spu(back, 0, 1));
			snap = (char *) malloc((size_t) n * 8u);
			if (!snap) {
				bad("cyc-sweep");
				free(buf);
				return;
			}
			memcpy(snap, buf, (size_t) n * 8u);
			segs[0] = buf;
			lens[0] = n * 8;
			rc = segs_ok(segs, lens, 1);
			sprintf(name, "cyc-%d-%d", dw, ptrs);
			/* A pointer that lands on the root is a cycle.
			 * 1.4.0 faults before a store. Any other shape clears.
			 */
			if (rc) {
				if (memcmp(buf, snap, (size_t) n * 8u))
					bad(name);
			} else {
				for (i = 0; i < n; i++) {
					if (get_word(buf + (size_t) i * 8u))
						bad(name);
				}
			}
			free(snap);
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
				putu(w, at, spu(off, 1, 0));
				continue;
			}
			if (i + 1 < depth && s == cs) {
				if (dfar)
					putu(w, at, fp(0, next_ptr * 8, 1));
				else if (far)
					putu(w, at, fp(0, next_ptr * 8, 0));
				else {
					off = next_body - (at + 1);
					putu(w, at, lpu(off, 6, count));
				}
				continue;
			}
			if (i + 1 < depth && shape == FAN_ALL) {
				off = next_body - (at + 1);
				putu(w, at, lpu(off, 6, count));
				continue;
			}
			if (shape == FAN_BOTH && count > 1 && s == 1) {
				off = (list_at + 1) - (at + 1);
				putu(w, at, lpu(off, 6, 1));
				continue;
			}
			if (shape == FAN_STRUCT && count > 1 && s == 1) {
				off = struct_at - (at + 1);
				putu(w, at, spu(off, 1, 0));
				continue;
			}
			if (shape == FAN_COMP && count > 1 && s == 1) {
				off = comp_at - (at + 1);
				putu(w, at, lpu(off, 7, 1));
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

/* The child applies the clear.
 * A walk that does not return fails the row.
 * The parent keeps the wall clock.
 */
static void raw_row(const char *name, const uint64_t *in, int words,
		int seglen, int want, const uint64_t *exp)
{
	pid_t pid;
	int st;
	struct timespec a, z;

	if (clock_gettime(CLOCK_MONOTONIC, &a)) {
		bad(name);
		return;
	}
	pid = fork();
	if (pid < 0) {
		bad(name);
		return;
	}
	if (!pid) {
		struct capn c;
		struct capn_segment seg;
		char *b = (char *) malloc((size_t) (words + 1) * 8u);
		int i, rc;

		signal(SIGALRM, SIG_DFL);
		alarm(2);
		if (!b)
			_exit(1);
		memset(b, 0x5a, (size_t) (words + 1) * 8u);
		for (i = 0; i < words; i++)
			put_word(b + (size_t) i * 8u, in[i]);
		capn_init_malloc(&c);
		attach(&c, &seg, b, (size_t) (words + 1) * 8u);
		seg.len = (size_t) seglen * 8u;
		rc = capn_setp(capn_root(&c), 0, nul());
		if (rc != want)
			_exit(1);
		for (i = 0; i < words; i++) {
			if (get_word(b + (size_t) i * 8u) != exp[i])
				_exit(1);
		}
		if ((unsigned char) b[words * 8] != 0x5a)
			_exit(1);
		capn_free(&c);
		free(b);
		_exit(0);
	}
	{
		struct timespec sl;

		sl.tv_sec = 0;
		sl.tv_nsec = 20000000L;
		for (;;) {
			pid_t got = waitpid(pid, &st, WNOHANG);

			if (got == pid)
				break;
			if (got < 0 || clock_gettime(CLOCK_MONOTONIC, &z)) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
				bad(name);
				return;
			}
			if ((z.tv_sec - a.tv_sec) * 1000000000ll +
			    (z.tv_nsec - a.tv_nsec) >= 3000000000ll) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
				bad(name);
				return;
			}
			nanosleep(&sl, NULL);
		}
	}
	if (!WIFEXITED(st) || WEXITSTATUS(st))
		bad(name);
}

/* A chain longer than 1, 12, or 64 still clears.
 * A cycle past those lengths returns -1 and the bytes stay.
 */
static void link_chain(int n, int cyc, const char *name)
{
	uint64_t *in = (uint64_t *) calloc((size_t) n + 1u, sizeof *in);
	uint64_t *exp = (uint64_t *) calloc((size_t) n + 1u, sizeof *exp);
	int i, words;

	if (!in || !exp) {
		bad(name);
		free(in);
		free(exp);
		return;
	}
	words = cyc ? n : n + 1;
	for (i = 0; i < n - 1; i++)
		in[i] = sp(0, 0, 1);
	if (cyc) {
		in[n - 1] = spu(-n, 0, 1);
		memcpy(exp, in, (size_t) words * sizeof *exp);
	} else {
		in[n - 1] = sp(0, 1, 0);
		in[n] = 0xa5a5a5a5a5a5a5a5ull;
	}
	raw_row(name, in, words, words, cyc ? -1 : 0, exp);
	free(in);
	free(exp);
}

static void fan_back(int count, int slot, uint64_t edge, const char *name)
{
	uint64_t *in = (uint64_t *) calloc((size_t) count + 1u, sizeof *in);

	if (!in) {
		bad(name);
		return;
	}
	in[0] = sp(0, 0, count);
	in[1 + slot] = edge;
	raw_row(name, in, count + 1, count + 1, -1, in);
	free(in);
}

static void side_cycle(int depth, const char *name)
{
	int words = depth * 3;
	uint64_t *in = (uint64_t *) calloc((size_t) words, sizeof *in);
	int i;

	if (!in) {
		bad(name);
		return;
	}
	for (i = 0; i < depth; i++) {
		int at = 3 * i + 2;

		in[3 * i] = sp(0, 0, 2);
		if (i + 1 < depth)
			in[at] = sp(0, 0, 2);
		else
			in[at] = spu(-(at + 1), 0, 2);
	}
	raw_row(name, in, words, words, -1, in);
	free(in);
}

static void bound_rows(void)
{
	uint64_t decoy[131];
	uint64_t z[131];

	link_chain(2, 0, "chain2");
	link_chain(2, 1, "cyc2");
	link_chain(13, 0, "chain13");
	link_chain(13, 1, "cyc13");
	link_chain(65, 0, "chain65");
	link_chain(65, 1, "cyc65");
	fan_back(129, 128, 0x00010000fffffffcull, "fan129");
	fan_back(128, 127, spu(-(127 + 2), 0, 1), "fan128");
	fan_back(140, 135, spu(-(135 + 2), 0, 1), "fan140");
	side_cycle(26, "side26");
	memset(decoy, 0, sizeof decoy);
	memset(z, 0, sizeof z);
	decoy[0] = sp(0, 0, 130);
	decoy[129] = sp(0, 1, 0);
	decoy[130] = 0xa5a5a5a5a5a5a5a5ull;
	raw_row("decoy130", decoy, 131, 131, 0, z);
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
 * A body that runs past that page faults before a store.
 * The pointer and the bytes stay. The guard is not read.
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
		/* 100 data words starting at word 1. The guard layout
		 * faults before a store. The pointer and the 0xAB stay.
		 */
		if (rc == 0 || get_word(segp) != (100ull << 32))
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

/* The clear reserves frames and the table in one block.
 * A sanitizer build compiles this function with an empty body.
 */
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
	if (rc || malloc_calls != 3 || malloc_bytes != 7688)
		bad("copy-stacks");
	capn_free(&c);
#endif
}

/* Layouts of at most eight words whose body covers the pointer.
 * Success from C++ 1.4.0 is matched byte for byte.
 * A throw from that release returns -1 and leaves every byte unchanged.
 * Faults from that release return -1 and the bytes stay.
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

static void ov_tally(const uint64_t *w, void *ud)
{
	(void) w;
	*(int *) ud += 1;
}

static int ov_nlayouts(void)
{
	int n = 0;

	ov_each_layout(ov_tally, &n);
	return n;
}

/* The table is little-endian so a big-endian host reads the same rows. */
static int ov_load(FILE *fp, long sz)
{
	unsigned char *raw;
	long at = 0;
	int i;
	int n = ov_nlayouts();

	if (n < 1 || sz < (long) n * 2L)
		return 1;
	raw = (unsigned char *) malloc((size_t) sz);
	ov_tab = (struct ov_exp *) malloc((size_t) n * sizeof *ov_tab);
	if (!raw || !ov_tab || fread(raw, (size_t) sz, 1, fp) != 1)
		return 1;
	for (i = 0; i < n; i++) {
		unsigned char flags, mask;
		int k;

		if (at + 2 > sz)
			return 1;
		flags = raw[at++];
		mask = raw[at++];
		ov_tab[i].rc = (flags & 1) ? 0 : -1;
		ov_tab[i].sig = 0;
		ov_tab[i].can = 0x5a;
		for (k = 0; k < 8; k++) {
			ov_tab[i].w[k] = 0;
			if (mask & (1u << k)) {
				if (at + 8 > sz)
					return 1;
				ov_tab[i].w[k] = ov_le64(raw + at);
				at += 8;
			}
		}
	}
	free(raw);
	return at == sz ? 0 : 1;
}

/* A near struct or list whose body starts before the segment. */
static int ov_before(const uint64_t *w)
{
	int i;

	for (i = 0; i < 8; i++) {
		unsigned kind = (unsigned) (w[i] & 3u);
		int32_t off;

		if (w[i] == 0 || (kind != 0 && kind != 1))
			continue;
		off = (int32_t) w[i] >> 2;
		if (i + off + 1 < 0)
			return 1;
	}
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
		rc = (capn_setp)(root, 0, nil);
		sig = 0;
	}
	{
		int erc = exp->rc;
		int esig = exp->sig;
		int before = ov_before(w);

		/* A crash row returns -1 and does not signal. */
		if (esig == 11) {
			erc = -1;
			esig = 0;
		}
		/* A body that starts before the segment writes nothing. */
		if (before) {
			erc = -1;
			esig = 0;
		}
		if (rc != erc || (uint8_t) sig != (uint8_t) esig ||
		    (unsigned char) b[64] != (before ? 0x5a : exp->can)) {
			fprintf(stderr, "ov %d rc %d sig %d\n", ov_n, rc, sig);
			ov_n = -1;
		}
	}
	if (ov_n >= 0) {
		for (i = 0; i < 8; i++) {
			uint64_t want = ov_before(w) ? w[i] : exp->w[i];

			if (get_word(b + (size_t) i * 8u) != want) {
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
	bad_rows = ov_n != ov_nlayouts();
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
		 * A missed cycle dies here instead of holding the parent.
		 */
		signal(SIGALRM, SIG_DFL);
		alarm(10);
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

/* 0 when this acyclic chain clears every word. */
static int clear_far_len(int hops, int dbl)
{
	struct capn c;
	struct capn_segment seg;
	capn_ptr z;
	size_t words, i;
	char *b;
	int rc;

	words = dbl ? (size_t) hops * 3u + 1u : (size_t) hops + 2u;
	b = (char *) calloc(words, 8u);
	if (!b)
		return 2;
	if (!dbl) {
		for (i = 0; i < (size_t) hops; i++)
			put_word(b + i * 8u, fp(0, (int) ((i + 1u) * 8u), 0));
		put_word(b + (size_t) hops * 8u, sp(0, 1, 0));
		memset(b + ((size_t) hops + 1u) * 8u, 0xa5, 8);
	} else {
		int h;

		for (h = 0; h < hops; h++) {
			int base = h * 3;
			int last = h == hops - 1;

			put_word(b + (size_t) base * 8u,
					fp(0, (base + 1) * 8, 1));
			put_word(b + (size_t) (base + 1) * 8u,
					fp(0, (base + 3) * 8, 0));
			put_word(b + (size_t) (base + 2) * 8u,
					last ? sp(0, 0, 0) : sp(0, 0, 1));
		}
	}
	capn_init_malloc(&c);
	attach(&c, &seg, b, words * 8u);
	memset(&z, 0, sizeof z);
	rc = capn_setp(capn_root(&c), 0, z);
	if (rc) {
		capn_free(&c);
		free(b);
		return 1;
	}
	for (i = 0; i < words; i++) {
		if (get_word(b + i * 8u)) {
			capn_free(&c);
			free(b);
			return 1;
		}
	}
	capn_free(&c);
	free(b);
	return 0;
}

static int far_lengths(void)
{
	static const int lens[] = {64, 5000, 100000, 174000, 400000, 80000001};
	int i;

	for (i = 0; i < (int)(sizeof lens / sizeof lens[0]); i++) {
		if (clear_far_len(lens[i], 0))
			return 1;
		if (lens[i] <= 400000 && clear_far_len(lens[i], 1))
			return 1;
	}
	return 0;
}

static void *far_len_thread(void *arg)
{
	(void) arg;
	return (void *) (intptr_t) far_lengths();
}

static void far_stack_row(void)
{
	pthread_t th;
	pthread_attr_t at;
	void *ret = (void *) 1;

	if (far_lengths())
		bad("far-len");
	if (pthread_attr_init(&at)) {
		bad("far-len");
		return;
	}
	if (pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, far_len_thread, NULL)) {
		pthread_attr_destroy(&at);
		bad("far-len");
		return;
	}
	if (pthread_join(th, &ret) || ret)
		bad("far-len");
	pthread_attr_destroy(&at);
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

/* Earlier leaves are stored. The cycle slot and what follows stay.
 * `want` is the number of words that change.
 */
static int slot_same(const char *name, int rc, const char *snap,
		struct capn_segment *seg, size_t len, int want)
{
	size_t i;
	int n = 0;

	if (!seg || seg->len != len)
		n = -1;
	else {
		for (i = 0; i + 8 <= len; i += 8) {
			if (memcmp(snap + i, seg->data + i, 8))
				n++;
		}
	}
	if (rc == -1 && n == want)
		return 0;
	fprintf(stderr, "fail %s rc %d words %d\n", name, rc, n);
	fails++;
	return 1;
}

static void list_slot_cycle(int nslots, int at, const char *name)
{
	struct capn c;
	capn_ptr r, list, el, leaf, neu;
	char *snap;
	size_t len;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_struct_list(r.seg, 1, 0, nslots);
	el = capn_getp(list, 0, 0);
	if (!list.data || !el.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < nslots; i++) {
		leaf = capn_new_struct(r.seg, 8, 0);
		if (!leaf.data) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, i ? 0x11 : 0xa5, 8);
		if (capn_setp(el, i, leaf)) {
			bad(name);
			capn_free(&c);
			return;
		}
	}
	put_word(el.data + (size_t) at * 8u, spu(-1, 0, 1));
	neu = capn_new_struct(r.seg, 0, nslots);
	if (!neu.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	len = r.seg->len;
	snap = (char *) malloc(len);
	if (!snap) {
		bad(name);
		capn_free(&c);
		return;
	}
	memcpy(snap, r.seg->data, len);
	rc = capn_setp(list, 0, neu);
	/* C++ 1.4.0 zeros each leaf before the cycle, then throws.
	 * The cycle slot and everything after it stay.
	 */
	{
		size_t i;
		int n = 0;

		for (i = 0; i + 8 <= len; i += 8) {
			if (memcmp(snap + i, r.seg->data + i, 8))
				n++;
		}
		if (rc != -1 || n != at) {
			fprintf(stderr, "fail %s rc %d words %d\n", name, rc, n);
			fails++;
		}
	}
	free(snap);
	capn_free(&c);
}

/* Each element before the cycle is stored. The cycle element stays. */
static void list_el_cycle(int nel, int at, const char *name)
{
	struct capn c;
	capn_ptr r, list, el, leaf;
	char *snap;
	size_t len;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_struct_list(r.seg, nel, 0, 1);
	if (!list.data || capn_setp(r, 0, list)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < nel; i++) {
		el = capn_getp(list, i, 0);
		leaf = capn_new_struct(r.seg, 8, 0);
		if (!el.data || !leaf.data || capn_setp(el, 0, leaf)) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, i ? 0x11 : 0xa5, 8);
	}
	el = capn_getp(list, at, 0);
	if (!el.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	put_word(el.data, spu(-1, 0, 1));
	len = r.seg->len;
	snap = (char *) malloc(len);
	if (!snap) {
		bad(name);
		capn_free(&c);
		return;
	}
	memcpy(snap, r.seg->data, len);
	rc = capn_setp(r, 0, nul());
	slot_same(name, rc, snap, r.seg, len, at);
	free(snap);
	capn_free(&c);
}

/* A far pointer that lands on its own word is a cycle.
 * The list body is not stored.
 */
static void far_self_word(void)
{
	uint64_t in[2];

	in[0] = lp(0, 6, 1);
	in[1] = fp(0, 8, 0);
	raw_row("farself-el0", in, 2, 2, -1, in);
}

static void far_self_slot(int n, int at, const char *name)
{
	struct capn c;
	capn_ptr r, list, leaf;
	char *snap, *slot;
	size_t len, offb;
	int i, rc;
	uint64_t far;

	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_ptr_list(r.seg, n);
	if (!list.data || capn_setp(r, 0, list)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		if (i == at)
			continue;
		leaf = capn_new_struct(r.seg, 8, 0);
		if (!leaf.data || capn_setp(list, i, leaf)) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
	}
	slot = list.data + (size_t) at * 8u;
	offb = (size_t) (slot - r.seg->data);
	far = ((uint64_t) (offb / 8u) << 3) | 2ull;
	put_word(slot, far);
	len = r.seg->len;
	snap = (char *) malloc(len);
	if (!snap) {
		bad(name);
		capn_free(&c);
		return;
	}
	memcpy(snap, r.seg->data, len);
	rc = capn_setp(r, 0, nul());
	slot_same(name, rc, snap, r.seg, len, at);
	free(snap);
	capn_free(&c);
}

struct side_job {
	capn_ptr root;
	int rc;
};

static void *side_clear(void *p)
{
	struct side_job *j = p;

	j->rc = capn_setp(j->root, 0, nul());
	return NULL;
}

static void on_stack(struct capn *c, capn_ptr root, size_t stack,
		const char *name)
{
	pthread_t th;
	pthread_attr_t at;
	struct side_job j;
	int st;

	j.root = root;
	j.rc = 9;
	if (pthread_attr_init(&at) || pthread_attr_setstacksize(&at, stack)) {
		bad(name);
		return;
	}
	st = pthread_create(&th, &at, side_clear, &j);
	pthread_attr_destroy(&at);
	if (st || pthread_join(th, NULL) || j.rc) {
		bad(name);
		capn_free(c);
		return;
	}
	capn_free(c);
}

/* Slot 0 names the next node and slot 1 names a leaf, or the reverse.
 * The clear runs on a 64 KiB thread.
 */
static void side_nest(int n, int leaf_slot, const char *name)
{
	struct capn c;
	capn_ptr r, cur;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	cur = capn_new_struct(r.seg, 0, 2);
	if (!cur.data || capn_setp(r, 0, cur)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr leaf = capn_new_struct(r.seg, 0, 1);
		capn_ptr nxt = nul();

		if (i + 1 < n)
			nxt = capn_new_struct(r.seg, 0, 2);
		if (!leaf.data || (i + 1 < n && !nxt.data)) {
			bad(name);
			capn_free(&c);
			return;
		}
		if (capn_setp(cur, leaf_slot, leaf) ||
		    (i + 1 < n && capn_setp(cur, 1 - leaf_slot, nxt))) {
			bad(name);
			capn_free(&c);
			return;
		}
		cur = nxt;
	}
	on_stack(&c, r, 64u * 1024u, name);
}

/* Each list element is a struct with a leaf and a nested struct. */
static void list_struct_row(int n, const char *name)
{
	struct capn c;
	capn_ptr r, list;
	int i;

	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_struct_list(r.seg, n, 0, 2);
	if (!list.data || capn_setp(r, 0, list)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr el = capn_getp(list, i, 0);
		capn_ptr nest = capn_new_struct(r.seg, 0, 2);
		capn_ptr leaf = capn_new_struct(r.seg, 0, 1);

		if (!el.data || !nest.data || !leaf.data ||
		    capn_setp(el, 0, nest) || capn_setp(el, 1, leaf) ||
		    capn_setp(nest, 1, leaf)) {
			bad(name);
			capn_free(&c);
			return;
		}
	}
	on_stack(&c, r, 64u * 1024u, name);
}

#if !ZERO_ASAN
/* A failed malloc at any index leaves the segment unchanged.
 * This shape clears inside the two heap blocks.
 */
static void alloc_pad(int kind, int words, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	capn_ptr r, obj, el, a, b;
	char *buf, *img;
	size_t built, i;
	int limit;

	capn_init_malloc(&c);
	r = capn_root(&c);
	if (kind) {
		obj = capn_new_ptr_list(r.seg, 2);
		el = obj;
	} else {
		obj = capn_new_struct_list(r.seg, 1, 0, 2);
		el = capn_getp(obj, 0, 0);
	}
	a = capn_new_struct(r.seg, 8, 0);
	b = capn_new_struct(r.seg, 8, 0);
	if (!obj.data || !el.data || !a.data || !b.data ||
	    capn_setp(r, 0, obj) || capn_setp(el, 0, a) ||
	    capn_setp(el, 1, b)) {
		bad(name);
		capn_free(&c);
		return;
	}
	memset(a.data, 0xa5, 8);
	memset(b.data, 0xa5, 8);
	built = r.seg->len;
	buf = (char *) calloc((size_t) words, 8u);
	img = (char *) malloc((size_t) words * 8u);
	if (!buf || !img || built > (size_t) words * 8u) {
		bad(name);
		free(buf);
		free(img);
		capn_free(&c);
		return;
	}
	memcpy(buf, r.seg->data, built);
	capn_free(&c);
	for (limit = 0; limit <= 8; limit++) {
		int rc;
		char tag[64];

		memcpy(img, buf, (size_t) words * 8u);
		memset(&c, 0, sizeof c);
		attach(&c, &seg, img, (size_t) words * 8u);
		malloc_arm = 1;
		malloc_fail = 1;
		malloc_limit = limit;
		malloc_calls = 0;
		malloc_bytes = 0;
		rc = capn_setp(capn_root(&c), 0, nul());
		sprintf(tag, "%s-%d", name, limit);
		if (rc == -1) {
			for (i = 0; i < (size_t) words; i++) {
				if (get_word(img + i * 8u) !=
				    get_word(buf + i * 8u)) {
					bad(tag);
					break;
				}
			}
		} else if (rc != 0) {
			bad(tag);
		} else if (!under_vg() && !walk_heap_ok()) {
			bad(tag);
		}
		malloc_arm = 0;
		malloc_fail = 0;
		capn_free(&c);
	}
	free(buf);
	free(img);
}
#endif

static void dfar_end_row(void)
{
	uint64_t w[8];
	char b[128];
	struct capn c;
	struct capn_segment seg;
	int i, rc;
	long ps;
	char *map, *segp;
	pid_t pid;
	int st;

	memset(w, 0, sizeof w);
	w[0] = 0x36;
	w[3] = 0x6;
	w[6] = 0x1a;
	w[7] = 0x0001000000000000ull;
	for (i = 0; i < 2; i++) {
		memset(b, 0x5a, sizeof b);
		for (rc = 0; rc < 8; rc++)
			put_word(b + rc * 8, w[rc]);
		memset(&c, 0, sizeof c);
		attach(&c, &seg, b, 64);
		if (i)
			seg.cap = 128;
		rc = capn_setp(capn_root(&c), 0, nul());
		if (rc)
			bad(i ? "dfar-room" : "dfar-exact");
		for (rc = 0; rc < 8; rc++) {
			if (get_word(b + rc * 8))
				bad(i ? "dfar-room" : "dfar-exact");
		}
		if ((unsigned char) b[64] != 0x5a)
			bad(i ? "dfar-room" : "dfar-exact");
	}
	ps = sysconf(_SC_PAGESIZE);
	map = mmap(NULL, (size_t) ps * 2, PROT_READ | PROT_WRITE,
		MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (map == MAP_FAILED) {
		bad("dfar-guard");
		return;
	}
	if (mprotect(map + ps, (size_t) ps, PROT_NONE)) {
		bad("dfar-guard");
		munmap(map, (size_t) ps * 2);
		return;
	}
	segp = map + ps - 64;
	pid = fork();
	if (pid == 0) {
		int k;
		memset(segp, 0, 64);
		for (k = 0; k < 8; k++)
			put_word(segp + k * 8, w[k]);
		memset(&c, 0, sizeof c);
		attach(&c, &seg, segp, 64);
		rc = capn_setp(capn_root(&c), 0, nul());
		map[0] = (char) rc;
		_exit(rc ? 1 : 0);
	}
	waitpid(pid, &st, 0);
	if (!WIFEXITED(st) || WEXITSTATUS(st) || map[0])
		bad("dfar-guard");
	for (i = 0; i < 8; i++) {
		if (get_word(segp + i * 8))
			bad("dfar-guard");
	}
	munmap(map, (size_t) ps * 2);
}

static void overlap5_row(void)
{
	uint64_t in[6], exp[6];

	memset(in, 0, sizeof in);
	memset(exp, 0, sizeof exp);
	in[0] = 0x0002000000000000ull;
	in[1] = 0x0000000200000004ull;
	in[2] = 0x1e;
	in[3] = 0x2a;
	in[4] = 0x1111111111111111ull;
	in[5] = 0x5a5a5a5a5a5a5a5aull;
	exp[5] = in[5];
	raw_row("overlap-5", in, 6, 6, 0, exp);
}

static void seal_fail_row(size_t off, const char *name)
{
	size_t need = off + 32;
	char *base, *img;
	struct capn c;
	struct capn_segment seg;
	capn_ptr p;
	uint64_t w = 0x0001000000000000ull;
	int rc;

	base = mmap(NULL, need, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (base == MAP_FAILED) {
		bad(name);
		return;
	}
	img = (char *) malloc(32);
	if (!img) {
		bad(name);
		munmap(base, need);
		return;
	}
	put_word(base + off, w);
	put_word(base + off + 8, w);
	put_word(base + off + 16, w);
	put_word(base + off + 24, 0);
	memcpy(img, base + off, 32);
	memset(&c, 0, sizeof c);
	attach(&c, &seg, base, need);
	memset(&p, 0, sizeof p);
	p.type = CAPN_STRUCT;
	p.ptrs = 1;
	p.data = base + off;
	p.seg = &seg;
	rc = (capn_setp)(p, 0, nul());
	if (rc != -1 || memcmp(base + off, img, 32))
		bad(name);
	free(img);
	munmap(base, need);
}

static void seal_off_row(size_t off, const char *name)
{
	size_t need = off + 32;
	char *base;
	struct capn c;
	struct capn_segment seg;
	capn_ptr p;
	int i, rc;
	uint64_t w = 0x0001000000000000ull;

	base = mmap(NULL, need, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (base == MAP_FAILED) {
		bad(name);
		return;
	}
	put_word(base + off, w);
	put_word(base + off + 8, w);
	put_word(base + off + 16, w);
	put_word(base + off + 24, 0);
	memset(&c, 0, sizeof c);
	attach(&c, &seg, base, need);
	memset(&p, 0, sizeof p);
	p.type = CAPN_STRUCT;
	p.ptrs = 1;
	p.data = base + off;
	p.seg = &seg;
	rc = (capn_setp)(p, 0, nul());
	if (rc)
		bad(name);
	for (i = 0; i < 4; i++) {
		if (get_word(base + off + (size_t) i * 8))
			bad(name);
	}
	munmap(base, need);
}

#if !ZERO_ASAN
static void alloc_index_row(void)
{
	struct capn c, sc;
	struct capn_segment *seg;
	capn_ptr r, slot, neu, src;
	char *img;
	size_t n;
	int limit, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	slot = capn_new_struct(r.seg, 0, 1);
	neu = capn_new_struct(r.seg, 8, 0);
	if (!slot.data || !neu.data) {
		bad("alloc-idx");
		capn_free(&c);
		return;
	}
	memset(neu.data, 0xa5, 8);
	capn_setp(slot, 0, neu);
	capn_setp(r, 0, slot);
	seg = r.seg;
	seg->len = seg->cap;
	n = seg->len;
	img = (char *) malloc(n ? n : 1);
	if (!img) {
		bad("alloc-idx");
		capn_free(&c);
		return;
	}
	memcpy(img, seg->data, n);
	capn_init_malloc(&sc);
	src = capn_new_struct(capn_root(&sc).seg, 8, 1);
	if (!src.data) {
		bad("alloc-idx");
		free(img);
		capn_free(&sc);
		capn_free(&c);
		return;
	}
	memset(src.data, 0x22, 8);
	for (limit = 0; limit <= 8; limit++) {
		memcpy(seg->data, img, n);
		seg->len = seg->cap;
		malloc_arm = 1;
		malloc_fail = 1;
		malloc_limit = limit;
		malloc_calls = 0;
		malloc_bytes = 0;
		rc = (capn_setp)(slot, 0, src);
		malloc_arm = 0;
		malloc_fail = 0;
		if (rc == -1) {
			if (memcmp(seg->data, img, n))
				bad("alloc-idx");
		} else if (rc != 0) {
			bad("alloc-idx");
		}
	}
	malloc_limit = 2;
	free(img);
	capn_free(&sc);
	capn_free(&c);
	{
		enum { W = 32769 };
		char *buf = (char *) calloc((size_t) W, 8);
		char *before = (char *) malloc((size_t) W * 8);
		struct capn f;
		struct capn_segment fs;
		capn_ptr list, el;

		if (!buf || !before) {
			bad("alloc-list");
			free(buf);
			free(before);
			return;
		}
		memset(&f, 0, sizeof f);
		attach(&f, &fs, buf, 0);
		fs.cap = (size_t) W * 8;
		list = capn_new_struct_list(&fs, 1, 0, 2);
		el = capn_getp(list, 0, 0);
		if (!list.data || !el.data) {
			bad("alloc-list");
			free(buf);
			free(before);
			return;
		}
		put_word(el.data, 0x0001000000000000ull);
		put_word(el.data + 8, 0x11);
		fs.len = fs.cap;
		memcpy(before, buf, (size_t) W * 8);
		capn_init_malloc(&sc);
		src = capn_new_struct(capn_root(&sc).seg, 8, 0);
		if (!src.data) {
			bad("alloc-list");
			capn_free(&sc);
			free(buf);
			free(before);
			return;
		}
		memset(src.data, 0x22, 8);
		for (limit = 0; limit <= 4; limit++) {
			memcpy(buf, before, (size_t) W * 8);
			fs.len = fs.cap;
			malloc_arm = 1;
			malloc_fail = 1;
			malloc_limit = limit;
			malloc_calls = 0;
			rc = (capn_setp)(el, 0, src);
			malloc_arm = 0;
			malloc_fail = 0;
			if (rc != -1 || memcmp(buf, before, (size_t) W * 8))
				bad("alloc-list");
		}
		malloc_limit = 2;
		capn_free(&sc);
		free(buf);
		free(before);
	}
}

static int nseg_of(struct capn *c)
{
	int n = 0;
	struct capn_segment *s;

	for (s = c->seglist; s; s = s->next)
		n++;
	return n;
}

static capn_ptr deep_src(struct capn *c)
{
	capn_ptr root, parent, child;

	capn_init_malloc(c);
	root = capn_root(c);
	parent = capn_new_struct(root.seg, 0, 1);
	child = capn_new_struct(root.seg, 8000, 0);
	if (!parent.data || !child.data) {
		bad("alloc-deep");
		return parent;
	}
	memset(child.data, 0xa5, 8000);
	if ((capn_setp)(parent, 0, child) || (capn_setp)(root, 0, parent))
		bad("alloc-deep");
	return parent;
}

static capn_ptr deep_slot(struct capn *c)
{
	capn_ptr root, slot, leaf;

	capn_init_malloc(c);
	root = capn_root(c);
	slot = capn_new_struct(root.seg, 8, 1);
	leaf = capn_new_struct(root.seg, 8, 0);
	if (!slot.data || !leaf.data) {
		bad("alloc-deep");
		return slot;
	}
	memset(slot.data, 0x22, 8);
	memset(leaf.data, 0x11, 8);
	if ((capn_setp)(slot, 0, leaf) || (capn_setp)(root, 0, slot))
		bad("alloc-deep");
	root.seg->len = root.seg->cap;
	return slot;
}

static void deep_fail(capn_ptr slot, capn_ptr src, int limit, const char *name)
{
	char *img;
	size_t n = slot.seg->len;
	int rc, ns;

	img = (char *) malloc(n ? n : 1);
	if (!img) {
		bad(name);
		return;
	}
	memcpy(img, slot.seg->data, n);
	ns = nseg_of(slot.seg->capn);
	malloc_arm = 1;
	malloc_fail = 1;
	malloc_limit = limit;
	malloc_calls = 0;
	malloc_bytes = 0;
	rc = (capn_setp)(slot, 0, src);
	malloc_arm = 0;
	malloc_fail = 0;
	if (rc != -1 || memcmp(slot.seg->data, img, n) ||
	    nseg_of(slot.seg->capn) != ns)
		bad(name);
	if (get_word(slot.seg->data + 16) != 0x0000000100000000ull ||
	    get_word(slot.seg->data + 24) != 0x1111111111111111ull)
		bad(name);
	free(img);
}

static void alloc_deep_row(void)
{
	struct capn src, comp, dst;
	capn_ptr parent, list, el, leaf, slot;
	int limit;

	parent = deep_src(&src);
	for (limit = 0; limit <= 2; limit++) {
		slot = deep_slot(&dst);
		deep_fail(slot, parent, limit, "alloc-nest");
		capn_free(&dst);
	}
	capn_init_malloc(&comp);
	list = capn_new_struct_list(capn_root(&comp).seg, 1, 0, 1);
	el = capn_getp(list, 0, 0);
	leaf = capn_new_struct(list.seg, 8, 0);
	if (!list.data || !el.data || !leaf.data) {
		bad("alloc-comp");
		capn_free(&comp);
		capn_free(&src);
		malloc_limit = 2;
		return;
	}
	memset(leaf.data, 0xa5, 8);
	if ((capn_setp)(el, 0, leaf))
		bad("alloc-comp");
	for (limit = 0; limit <= 2; limit++) {
		slot = deep_slot(&dst);
		deep_fail(slot, list, limit, "alloc-comp");
		capn_free(&dst);
	}
	malloc_limit = 2;
	capn_free(&comp);
	capn_free(&src);
}

#endif

struct deep_job {
	capn_ptr root;
	int rc;
};

static void *deep_clear(void *p)
{
	struct deep_job *j = p;

	j->rc = capn_setp(j->root, 0, nul());
	return NULL;
}

static int clear_64k(struct capn *c, const char *name)
{
	pthread_t th;
	pthread_attr_t at;
	struct deep_job j;

	j.root = capn_root(c);
	j.rc = 9;
	if (pthread_attr_init(&at) ||
	    pthread_attr_setstacksize(&at, 64u * 1024u)) {
		bad(name);
		return -1;
	}
	if (pthread_create(&th, &at, deep_clear, &j) || pthread_join(th, NULL)) {
		pthread_attr_destroy(&at);
		bad(name);
		return -1;
	}
	pthread_attr_destroy(&at);
	if (j.rc) {
		bad(name);
		return -1;
	}
	return 0;
}

/* One pointer per node. The clear stays on a 64 KiB stack. */
static void deep_chain(int n, const char *name)
{
	int words = n + 1;
	char *b = (char *) calloc((size_t) words, 8);
	struct capn c;
	struct capn_segment seg;
	int i;

	if (!b) {
		bad(name);
		return;
	}
	for (i = 0; i < n - 1; i++)
		put_word(b + (size_t) i * 8u, sp(0, 0, 1));
	put_word(b + (size_t) (n - 1) * 8u, sp(0, 1, 0));
	memset(&c, 0, sizeof c);
	attach(&c, &seg, b, (size_t) words * 8u);
	if (!clear_64k(&c, name)) {
		for (i = 0; i < words; i++) {
			if (get_word(b + (size_t) i * 8u)) {
				bad(name);
				break;
			}
		}
	}
	free(b);
}

/* Both slots name the next node. The clear stays on a 64 KiB stack. */
static void deep_ladder(int n, const char *name)
{
	int words = 1 + 2 * n;
	char *b = (char *) calloc((size_t) words, 8);
	struct capn c;
	struct capn_segment seg;
	int i;

	if (!b) {
		bad(name);
		return;
	}
	put_word(b, sp(0, 0, 2));
	for (i = 0; i < n; i++) {
		char *p = b + (size_t) (1 + 2 * i) * 8u;

		if (i + 1 == n) {
			put_word(p, 0);
			put_word(p + 8, 0);
		} else {
			put_word(p, sp(1, 0, 2));
			put_word(p + 8, sp(0, 0, 2));
		}
	}
	memset(&c, 0, sizeof c);
	attach(&c, &seg, b, (size_t) words * 8u);
	if (!clear_64k(&c, name)) {
		for (i = 0; i < words; i++) {
			if (get_word(b + (size_t) i * 8u)) {
				bad(name);
				break;
			}
		}
	}
	free(b);
}

/* Slot 0 is the next node. Slot 1 is a struct that holds another struct. */
static void deep_fan(int n, const char *name)
{
	struct capn c;
	capn_ptr r, cur;
	int i;
	size_t nz;

	capn_init_malloc(&c);
	r = capn_root(&c);
	cur = capn_new_struct(r.seg, 0, 2);
	if (!cur.data || capn_setp(r, 0, cur)) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < n; i++) {
		capn_ptr nxt = nul();
		capn_ptr mid = capn_new_struct(r.seg, 0, 1);
		capn_ptr inner = capn_new_struct(r.seg, 0, 1);
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (i + 1 < n)
			nxt = capn_new_struct(r.seg, 0, 2);
		if (!mid.data || !inner.data || !leaf.data ||
		    capn_setp(inner, 0, leaf) || capn_setp(mid, 0, inner) ||
		    capn_setp(cur, 0, i + 1 < n ? nxt : leaf) ||
		    capn_setp(cur, 1, mid)) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(leaf.data, 0xa5, 8);
		cur = nxt;
	}
	if (!clear_64k(&c, name)) {
		nz = 0;
		for (i = 0; i < (int) r.seg->len; i++) {
			if (r.seg->data[i])
				nz++;
		}
		if (nz)
			bad(name);
	}
	capn_free(&c);
}

static void plant_words(const char *name, int words, void (*fill)(char *))
{
	char *b = (char *) calloc((size_t) words, 8);
	char *img;
	struct capn c;
	struct capn_segment seg;
	int i, rc, ch;

	if (!b) {
		bad(name);
		return;
	}
	img = (char *) malloc((size_t) words * 8u);
	if (!img) {
		bad(name);
		free(b);
		return;
	}
	fill(b);
	memcpy(img, b, (size_t) words * 8u);
	memset(&c, 0, sizeof c);
	attach(&c, &seg, b, (size_t) words * 8u);
	rc = capn_setp(capn_root(&c), 0, nul());
	ch = 0;
	for (i = 0; i < words; i++) {
		if (memcmp(b + (size_t) i * 8u, img + (size_t) i * 8u, 8))
			ch++;
	}
	if (rc || !ch || get_word(b))
		bad(name);
	free(img);
	free(b);
}

static void fill_bdelta(char *b)
{
	put_word(b, sp(39999, 1, 0));
	put_word(b + 40000 * 8, 0x2222222222222222ull);
}

static void fill_pdelta(char *b)
{
	put_word(b, sp(0, 0, 1));
	put_word(b + 8, sp(39998, 0, 1));
	put_word(b + 40000 * 8, sp(0, 1, 0));
	put_word(b + 40001 * 8, 0x3333333333333333ull);
}

static void fill_nwords(char *b)
{
	put_word(b, sp(0, 40000, 30000));
	put_word(b + 16, 0x1111111111111111ull);
}

static void fill_wide(char *b)
{
	put_word(b, sp(40000, 40000, 0));
	memset(b + 40001 * 8, 0x11, 40000 * 8);
}

static void fill_nwords_z(char *b)
{
	memset(b, 0, 70002u * 8u);
	put_word(b, sp(0, 40000, 30000));
	put_word(b + 16, 0x1111111111111111ull);
}

static int nwords_zword(int i) { return i == 0 || i == 2; }

static void fill_far256(char *b)
{
	put_word(b, fp(0, 40000 * 8, 0));
	put_word(b + 40000 * 8, sp(40000, 1, 0));
	put_word(b + 80001 * 8, 0x2222222222222222ull);
}

static int bdelta_z(int i) { return i == 0 || i == 40000; }
static int far_z(int i) { return i == 0 || i == 40000 || i == 80001; }
static int wide_z(int i)
{
	return i == 0 || (i >= 40001 && i < 80001);
}

/* The words the clear owns become 0. Every other word stays. */
static void bytes_row(const char *name, int words, void (*fill)(char *),
		int (*zword)(int))
{
	char *b = (char *) malloc((size_t) words * 8u);
	char *img;
	struct capn c;
	struct capn_segment seg;
	int i, rc;

	if (!b) {
		bad(name);
		return;
	}
	img = (char *) malloc((size_t) words * 8u);
	if (!img) {
		bad(name);
		free(b);
		return;
	}
	memset(b, 0x5a, (size_t) words * 8u);
	fill(b);
	memcpy(img, b, (size_t) words * 8u);
	memset(&c, 0, sizeof c);
	attach(&c, &seg, b, (size_t) words * 8u);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc)
		bad(name);
	else {
		for (i = 0; i < words; i++) {
			if (zword(i)) {
				if (get_word(b + (size_t) i * 8u)) {
					bad(name);
					break;
				}
			} else if (memcmp(b + (size_t) i * 8u,
					img + (size_t) i * 8u, 8)) {
				bad(name);
				break;
			}
		}
	}
	free(img);
	free(b);
}

static void plant_rows(void)
{
	plant_words("plant-bdelta", 40002, fill_bdelta);
	plant_words("plant-delta", 40002, fill_pdelta);
	plant_words("plant-nwords", 70002, fill_nwords);
	bytes_row("plant-bdelta-bytes", 40002, fill_bdelta, bdelta_z);
	bytes_row("plant-wide", 80002, fill_wide, wide_z);
	bytes_row("far-256k", 80004, fill_far256, far_z);
	bytes_row("plant-nwords-bytes", 70002, fill_nwords_z, nwords_zword);
}

static void dfar_two_row(void)
{
	uint64_t in6[6] = { 0x26, 0, 0x6, 0, 0x12, 0 };
	uint64_t exp6[6] = { 0, 0, 0x6, 0, 0, 0 };
	uint64_t in5[5] = { 0x26, 0, 0x6, 0, 0x12 };
	uint64_t exp5[5] = { 0, 0, 0x6, 0, 0x12 };

	raw_row("dfar-2node-6", in6, 6, 6, 0, exp6);
	/* The 16-byte pad starts inside this segment and runs past it.
	 * Develop clears the far word and leaves the rest.
	 */
	raw_row("dfar-2node-5", in5, 5, 5, 0, exp5);
}

static void deep_rows(void)
{
	/* A 40-node ladder clears. Skipping the oldest path chunk on
	 * reinsert returns -1 and leaves the early words. A 40-deep
	 * cycle still returns -1 with the image unchanged, so this
	 * ladder is the row that catches that skip.
	 */
	deep_ladder(40, "reinsert-40");
	deep_ladder(4095, "ladder-4095");
	deep_ladder(4096, "ladder-4096");
	deep_ladder(4097, "ladder-4097");
	deep_ladder(12000, "ladder-12000");
	deep_ladder(100000, "ladder-100000");
	deep_ladder(999999, "ladder-999999");
	deep_ladder(1000001, "ladder-1000001");
	deep_ladder(4000000, "ladder-4000000");
	deep_fan(4095, "fan-4095");
	deep_fan(4096, "fan-4096");
	deep_fan(4097, "fan-4097");
	deep_fan(12000, "fan-12000");
	deep_fan(100000, "fan-100000");
	deep_chain(64, "chain-64");
	deep_chain(4000, "chain-4000");
}

static void list_cycle_rows(void)
{
	dfar_two_row();
	plant_rows();
	deep_rows();
	dfar_end_row();
	overlap5_row();
	seal_off_row(0, "seal-0");
	seal_off_row(0x3ffffff8u, "seal-high");
	seal_off_row(536870911ull * 8ull - 32ull, "seal-fit");
	seal_fail_row(0xfffffff8u, "seal-limit");
	seal_fail_row(0x100000000u, "seal-next");
	seal_fail_row(0x100000008u, "seal-end");
#if !ZERO_ASAN
	if (!under_vg()) {
		alloc_index_row();
		alloc_deep_row();
	}
#endif
	far_self_word();
	far_self_slot(4, 2, "farself-el2");
	side_nest(80, 1, "side-80");
	side_nest(100, 1, "side-100");
	side_nest(100, 0, "side-mix");
	list_struct_row(64, "list-struct-64");
#if !ZERO_ASAN
	if (!under_vg()) {
		alloc_pad(0, 32769, "alloc-comp-32769");
		alloc_pad(0, 40000, "alloc-comp-40000");
		alloc_pad(0, 100000, "alloc-comp-100000");
		alloc_pad(1, 32769, "alloc-plist-32769");
		alloc_pad(1, 40000, "alloc-plist-40000");
		alloc_pad(1, 100000, "alloc-plist-100000");
	}
#endif
	list_slot_cycle(4, 0, "slotcyc-0");
	list_slot_cycle(4, 1, "slotcyc-1");
	list_slot_cycle(4, 2, "slotcyc-2");
	list_slot_cycle(4, 3, "slotcyc-last");
	list_el_cycle(4, 0, "elcyc-0");
	list_el_cycle(4, 1, "elcyc-1");
	list_el_cycle(4, 2, "elcyc-2");
	list_el_cycle(4, 3, "elcyc-last");
}

static void vote_rows(void)
{
	uint64_t in[8], exp[8];
	uint64_t a[4], b[4], ea[4], eb[4];
	int i, dw, ps;

	in[0] = 0x0a;
	in[1] = 0x02;
	raw_row("far-2w", in, 2, 2, -1, in);

	memset(in, 0, sizeof in);
	in[0] = 0x12;
	in[2] = 0x0001000000000000ull;
	in[3] = 2;
	raw_row("far-struct", in, 4, 4, -1, in);

	memset(in, 0x5a, sizeof in);
	in[0] = 0x00070003fffffffcull;
	for (i = 1; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("off-7-3", in, 8, 8, -1, in);

	in[0] = 0x00010007fffffffcull;
	for (i = 1; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("off-1-7", in, 8, 8, -1, in);

	memset(in, 0x5a, sizeof in);
	in[0] = 0x00000003fffffff8ull;
	raw_row("off-2-d3", in, 8, 8, -1, in);

	in[0] = 0x00000004fffffff8ull;
	raw_row("off-2-d4", in, 8, 8, -1, in);

	in[0] = 0x00070003fffffff8ull;
	for (i = 1; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("off-2-p7", in, 8, 8, -1, in);

	in[0] = 0x1600000001ull;
	in[1] = 0x100000000ull;
	in[2] = 3;
	in[3] = 0x1111111111111111ull;
	exp[0] = exp[1] = exp[2] = 0;
	exp[3] = in[3];
	raw_row("cover-list", in, 4, 4, 0, exp);

	for (dw = 1; dw <= 3; dw++) {
		for (ps = 1; ps <= 4; ps++) {
			char name[32];

			in[0] = spu(-1, dw, ps);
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
			nest[4 * i + 1] = i == 9 ? spu(-2, 0, 2) : sp(2, 0, 2);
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

	{
		uint64_t nest[80];
		char *buf;
		struct capn c;
		struct capn_segment seg;
		capn_ptr z;
		int rc;
		int depth = 20;

		for (i = 0; i < depth; i++) {
			nest[4 * i] = sp(0, 0, 2);
			nest[4 * i + 1] = i == depth - 1 ? spu(-2, 0, 2) : sp(2, 0, 2);
			nest[4 * i + 2] = 0;
			nest[4 * i + 3] = 0;
		}
		buf = (char *)malloc((size_t)depth * 4u * 8u);
		if (!buf) {
			bad("nest20");
		} else {
			for (i = 0; i < depth * 4; i++)
				put_word(buf + i * 8, nest[i]);
			capn_init_malloc(&c);
			attach(&c, &seg, buf, (size_t)depth * 4u * 8u);
			memset(&z, 0, sizeof z);
			rc = capn_setp(capn_root(&c), 0, z);
			if (rc != -1)
				bad("nest20");
			for (i = 0; i < depth * 4; i++) {
				if (get_word(buf + i * 8) != nest[i])
					bad("nest20");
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

	/* One-word root whose pointer section is that same word. */
	in[0] = 0x00010000fffffffcull;
	raw_row("self-word", in, 1, 1, -1, in);

	/* sp(0,0,1), spu(-2,0,2): the child covers the parent. */
	in[0] = sp(0, 0, 1);
	in[1] = spu(-2, 0, 2);
	raw_row("child-back", in, 2, 2, -1, in);

	/* Parent data plus a three-pointer child that covers both words. */
	in[0] = sp(0, 1, 1);
	in[1] = 0x5a5a5a5a5a5a5a5aull;
	in[2] = spu(-3, 1, 3);
	for (i = 3; i < 6; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("cover-ps3", in, 6, 6, -1, in);

	/* List of five 4-byte elements, offset -2, over a 0x5a body. */
	for (i = 0; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	in[0] = 0x0000002cfffffff9ull;
	raw_row("list-off2", in, 8, 8, -1, in);

	/* Struct offset 6, three data words. Word 7 is inside the segment. */
	for (i = 0; i < 8; i++)
		in[i] = 0x5a5a5a5a5a5a5a5aull;
	in[0] = sp(6, 3, 0);
	/* Guard layout: the 24-byte body clear faults before a store. */
	raw_row("struct-w7", in, 8, 8, -1, in);

	/* Pointer list whose first element names a missing segment. */
	in[0] = 0x3e00000001ull;
	in[1] = 0x5a5a5a5a5a5a5a5aull;
	in[2] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("plist-3e", in, 3, 3, -1, in);

	/* Eight one-pointer structs, then a far landing on a capability. */
	{
		uint64_t chain[10];

		for (i = 0; i < 8; i++)
			chain[i] = sp(0, 0, 1);
		chain[8] = fp(0, 72, 0);
		chain[9] = 3;
		{
			uint64_t z[10] = {0};
			raw_row("eight-cap", chain, 10, 10, 0, z);
		}
	}
	for (i = 2; i <= 20; i++) {
		char name[24];

		sprintf(name, "near-lock-%d", i);
		near_row(i, name);
	}
	near_row(1000, "near-lock-1000");
}

static void panel_rows(void)
{
	uint64_t in[8], exp[8];
	int d;

	in[0] = sp(0, 1, 1);
	in[1] = 0x1111111111111111ull;
	in[2] = 3ull | (4ull << 32);
	{
		uint64_t z[3] = {0};
		raw_row("cap-child", in, 3, 3, 0, z);
	}

	/* A composite whose declared word count runs past the segment
	 * keeps that body.
	 */
	in[0] = lp(0, 7, 5);
	in[1] = sp(1, 1, 0);
	in[2] = 0x2222222222222222ull;
	in[3] = 0x3333333333333333ull;
	raw_row("comp-decl-past", in, 4, 4, -1, in);

	in[0] = sp(0, 0, 1);
	in[1] = 0x00010000fffffffcull;
	raw_row("self-ptr", in, 2, 2, -1, in);

	in[0] = 0x0001000000000000ull;
	in[1] = 0x00010000fffffffcull;
	in[2] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("self-body", in, 3, 3, -1, in);

	in[0] = 100ull << 32;
	for (d = 1; d < 8; d++)
		in[d] = 0xababababababababull;
	raw_row("over-8", in, 8, 8, -1, in);

	in[0] = 0x0000001600000001ull;
	in[1] = 0x00000001fffffff8ull;
	in[2] = 0x0000000100000004ull;
	in[3] = 0;
	in[4] = 0xa5a5a5a5a5a5a5a5ull;
	in[5] = 0x5a5a5a5a5a5a5a5aull;
	exp[0] = exp[1] = exp[2] = exp[3] = exp[4] = 0;
	exp[5] = in[5];
	raw_row("list-cover", in, 6, 5, 0, exp);

	in[0] = 0x000000000000000eull;
	in[1] = 0x0000000000000022ull;
	in[2] = 0x0001000000000000ull;
	for (d = 3; d < 8; d++)
		in[d] = 0x5a5a5a5a5a5a5a5aull;
	raw_row("dfar-5a", in, 8, 8, -1, in);

	for (d = 0; d < 3; d++) {
		int h;
		uint64_t badf[8];
		char name[24];

		for (h = 0; h < 3; h++)
			badf[h] = fp(h == d ? 0x5a5a5a5a : 0, (h + 1) * 8, 0);
		badf[3] = sp(0, 1, 0);
		badf[4] = 0xa5a5a5a5a5a5a5a5ull;
		sprintf(name, "badseg-%d", d);
		raw_row(name, badf, 5, 5, -1, badf);
	}
	{
		int slot;

		for (slot = 0; slot < 2; slot++) {
			uint64_t badf[8];
			char name[24];

			badf[0] = fp(slot == 0 ? 0x5a5a5a5a : 0, 8, 1);
			badf[1] = fp(slot == 1 ? 0x5a5a5a5a : 0, 24, 0);
			badf[2] = sp(0, 0, 1);
			badf[3] = fp(0, 32, 1);
			badf[4] = fp(0, 48, 0);
			badf[5] = sp(0, 0, 0);
			sprintf(name, "baddf-%d", slot);
			raw_row(name, badf, 6, 6, -1, badf);
		}
	}

	for (d = 1; d <= 64; d++)
		chain_depth_row(d);
	chain_depth_row(40000);
	chain_depth_row(100000);
	guard_over_row();
	copy_stack_row();
	{
		uint64_t in[8], z[8], keep[8];

		memset(z, 0, sizeof z);
		memset(in, 0, sizeof in);
		in[0] = 0x0002000000000000ull;
		in[1] = 0x0001000000000004ull;
		in[2] = 0x0001000000000000ull;
		in[3] = 0x0001000000000004ull;
		in[5] = 0x0001000000000000ull;
		in[6] = 0x0000000100000000ull;
		in[7] = 0x1111111111111111ull;
		raw_row("share-mid-a", in, 8, 8, 0, z);
		memset(in, 0, sizeof in);
		in[0] = 0x0002000000000000ull;
		in[1] = 0x0001000000000008ull;
		in[2] = 0x0001000000000008ull;
		in[4] = 0x0001000000000000ull;
		in[5] = 0x0001000000000000ull;
		raw_row("share-mid-b", in, 8, 8, 0, z);
		memset(in, 0x5a, sizeof in);
		memset(keep, 0x5a, sizeof keep);
		in[0] = 0xe;
		in[1] = 0xa;
		in[2] = 0x0000000100000000ull;
		keep[0] = 0;
		keep[1] = 0;
		keep[2] = 0;
		raw_row("dfar-clear", in, 8, 8, 0, keep);
	}
}

/* A cycle that does not return to the entry word still ends.
 * The acyclic twin of that length clears.
 * This shape clears inside the two heap blocks.
 */
static int span_build(uint64_t *w, int n, int far, int cycle)
{
	int i;

	for (i = 0; i < n; i++)
		w[i] = 0x5a5a5a5a5a5a5a5aull;
	if (far) {
		if (n < 12)
			return -1;
		w[0] = 0x12;
		for (i = 2; i <= 9; i++)
			w[i] = sp(0, 0, 1);
		w[10] = cycle ? spu(-6, 0, 1) : 0;
		return 0;
	}
	if (n < 21)
		return -1;
	for (i = 0; i < 20; i++)
		w[i] = sp(0, 0, 1);
	if (cycle)
		w[15] = spu(-8, 0, 1);
	else
		w[20] = 0;
	return 0;
}

static void span_expect(uint64_t *exp, int far, int cycle)
{
	int i;

	if (cycle)
		return;
	if (far) {
		exp[0] = 0;
		for (i = 2; i <= 10; i++)
			exp[i] = 0;
		return;
	}
	for (i = 0; i <= 20; i++)
		exp[i] = 0;
}

static int span_once(int n, int far, int cycle, int mode)
{
	uint64_t *in, *exp;
#if ZERO_ASAN
	if (mode == 2)
		return 0;
#else
	if (mode == 2 && under_vg())
		return 0;
#endif
	char *b;
	struct capn c;
	struct capn_segment seg;
	int i, rc;

	in = (uint64_t *) calloc((size_t) n, sizeof *in);
	exp = (uint64_t *) calloc((size_t) n, sizeof *exp);
	b = (char *) malloc((size_t) n * 8u + 1u);
	if (!in || !exp || !b) {
		free(in);
		free(exp);
		free(b);
		return 2;
	}
	if (span_build(in, n, far, cycle))
		return 2;
	memcpy(exp, in, (size_t) n * sizeof *in);
	span_expect(exp, far, cycle);
	memset(b, 0x5a, (size_t) n * 8u + 1u);
	for (i = 0; i < n; i++)
		put_word(b + (size_t) i * 8u, in[i]);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) n * 8u);
	seg.len = (size_t) n * 8u;
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = mode == 2;
		malloc_limit = 2;
		malloc_arm = 1;
		malloc_trace = getenv("ZERO_MARK_REPORT") != NULL;
	}
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
	malloc_limit = 2;
	malloc_trace = 0;
	if (getenv("ZERO_MARK_REPORT"))
		fprintf(stderr, "mark far %d cycle %d n %d mode %d rc %d calls %d bytes %zu\n",
				far, cycle, n, mode, rc, malloc_calls,
				malloc_bytes);
#endif
	if (mode == 2) {
		/* Limit 2 misses the frame chunk. Cycle or not, no store. */
		if (rc != -1) {
			capn_free(&c);
			free(b);
			free(in);
			free(exp);
			return 1;
		}
		for (i = 0; i < n; i++) {
			uint64_t got = get_word(b + (size_t) i * 8u);

			if (got != in[i]) {
				capn_free(&c);
				free(b);
				free(in);
				free(exp);
				return 1;
			}
		}
		capn_free(&c);
		free(b);
		free(in);
		free(exp);
		return 0;
	}
	if (rc != (cycle ? -1 : 0)) {
		capn_free(&c);
		free(b);
		free(in);
		free(exp);
		return 1;
	}
	for (i = 0; i < n; i++) {
		if (get_word(b + (size_t) i * 8u) != exp[i]) {
			capn_free(&c);
			free(b);
			free(in);
			free(exp);
			return 1;
		}
	}
	if ((unsigned char) b[n * 8] != 0x5a) {
		capn_free(&c);
		free(b);
		free(in);
		free(exp);
		return 1;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		if (!walk_heap_ok())
			rc = -2;
		if (rc == -2) {
			capn_free(&c);
			free(b);
			free(in);
			free(exp);
			return 1;
		}
	}
#endif
	capn_free(&c);
	free(b);
	free(in);
	free(exp);
	return 0;
}

static void span_row(int n, int far, int cycle, int mode)
{
	char name[64];
	pid_t pid;
	int st;
	struct timespec a, z;
	long long ns;

	if (mode == 2)
		sprintf(name, "mark-fail-%d", n);
	else
		sprintf(name, "%s-%s-%d", far ? "far" : "direct",
				cycle ? "cyc" : "chain", n);
	if (clock_gettime(CLOCK_MONOTONIC, &a)) {
		bad(name);
		return;
	}
	pid = fork();
	if (pid < 0) {
		bad(name);
		return;
	}
	if (!pid) {
		/* An earlier empty SIGALRM handler must not survive into the child.
		 * The default action kills a hang with signal 14.
		 */
		signal(SIGALRM, SIG_DFL);
		alarm(2);
		_exit(span_once(n, far, cycle, mode));
	}
	{
		struct timespec sl;

		sl.tv_sec = 0;
		sl.tv_nsec = 20000000L;
		for (;;) {
			pid_t got = waitpid(pid, &st, WNOHANG);

			if (got == pid)
				break;
			if (got < 0 || clock_gettime(CLOCK_MONOTONIC, &z)) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
				bad(name);
				return;
			}
			ns = (z.tv_sec - a.tv_sec) * 1000000000ll +
				(z.tv_nsec - a.tv_nsec);
			if (ns >= 2000000000ll) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
				bad(name);
				return;
			}
			nanosleep(&sl, NULL);
		}
	}
	if (!WIFEXITED(st) || WEXITSTATUS(st))
		bad(name);
}

static void span_rows(void)
{
	static const int lens[] = {8192, 8193, 32768, 32769, 40000};
	int i;

	for (i = 0; i < (int) (sizeof lens / sizeof lens[0]); i++) {
		span_row(lens[i], 1, 1, 0);
		span_row(lens[i], 1, 0, 0);
		span_row(lens[i], 0, 1, 0);
		span_row(lens[i], 0, 0, 0);
	}
	span_row(32769, 0, 0, 2);
	span_row(40000, 1, 1, 2);
}

static uint64_t qrd(const char *p)
{
	uint64_t w;

	memcpy(&w, p, 8);
	return w;
}

static void qwr(char *p, uint64_t w)
{
	memcpy(p, &w, 8);
}

static capn_ptr qnul(void)
{
	capn_ptr z;

	memset(&z, 0, sizeof z);
	return z;
}

/* Both slots name the next node. The clear stays linear through 8192. */
static uint64_t seg_fnv(struct capn *c)
{
	uint64_t h = 14695981039346656037ull;
	struct capn_segment *s;
	size_t i;

	for (s = c->seglist; s; s = s->next) {
		for (i = 0; i < s->len; i++) {
			h ^= (unsigned char) s->data[i];
			h *= 1099511628211ull;
		}
	}
	return h;
}

/* Cleared ladder bytes, matched to the base library on this layout. */
static uint64_t ladder_ref(int n)
{
	switch (n) {
	case 512: return 0x79b8627cfb8ee685ull;
	case 1024: return 0x3302d4457b988e97ull;
	case 2048: return 0x89da60e4ac26be57ull;
	case 4096: return 0xff620595ab2f4845ull;
	case 8192: return 0x2097728b0d978745ull;
	case 100000: return 0x991b3c3ee0568b05ull;
	default: return 1;
	}
}

static void api_ladder(int n)
{
	struct capn c;
	capn_ptr r, prev;
	struct timespec a, b;
	int i, rc;
	double us;
	char name[32];

	snprintf(name, sizeof name, "ladder-%d", n);
	capn_init_malloc(&c);
	r = capn_root(&c);
	prev = capn_new_struct(r.seg, 0, 2);
	if (!prev.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 1; i < n; i++) {
		capn_ptr node = capn_new_struct(r.seg, 0, 2);

		if (!node.data || capn_setp(node, 0, prev) ||
		    capn_setp(node, 1, prev)) {
			bad(name);
			capn_free(&c);
			return;
		}
		prev = node;
	}
	if (capn_setp(r, 0, prev)) {
		bad(name);
		capn_free(&c);
		return;
	}
	if (row_enter(name)) {
		capn_free(&c);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	rc = capn_setp(r, 0, qnul());
	clock_gettime(CLOCK_MONOTONIC, &b);
	row_leave();
	us = (double) (b.tv_sec - a.tv_sec) * 1e6 +
		(double) (b.tv_nsec - a.tv_nsec) / 1e3;
	if (rc || seg_fnv(&c) != ladder_ref(n) ||
	    (!ZERO_ASAN && us > 2000000.0))
		bad(name);
	capn_free(&c);
}

/* A pointer list of N one-word structs, then a diamond of depth k. */
static uint64_t image_hash(struct capn *c)
{
	struct capn_segment *s;
	uint64_t h = 14695981039346656037ull;
	size_t i;

	for (s = c->seglist; s; s = s->next) {
		unsigned char *p = (unsigned char *) s->data;

		h ^= (uint64_t) s->len;
		h *= 1099511628211ull;
		for (i = 0; i < s->len; i++) {
			h ^= p[i];
			h *= 1099511628211ull;
		}
	}
	return h;
}

static const uint64_t span_exp[8] = {
	0x7334c7f85c552a5full, 0xa34c5e0d00cc05dfull,
	0xf02dbfb9fe93b14full, 0x6a949870c2f54ccfull,
	0x61e07e44becedb4full, 0xaa94fa7c330076cfull,
	0x1577d7e935a1974full, 0x37f2bf87d98332cfull
};

static int span_slot(int spans, int depth)
{
	if (spans == 31 && depth == 24)
		return 0;
	if (spans == 31 && depth == 64)
		return 1;
	if (spans == 32 && depth == 24)
		return 2;
	if (spans == 32 && depth == 64)
		return 3;
	if (spans == 64 && depth == 24)
		return 4;
	if (spans == 64 && depth == 64)
		return 5;
	if (spans == 128 && depth == 24)
		return 6;
	if (spans == 128 && depth == 64)
		return 7;
	return -1;
}

static int span_image(struct capn *c, int spans, int depth)
{
	uint64_t h = image_hash(c);
	int slot = span_slot(spans, depth);

	if (slot < 0)
		return 0;
	return h == span_exp[slot];
}

static void span_diamond(int spans, int depth)
{
	struct capn c;
	capn_ptr r, list, prev;
	int i, rc;
	char name[40];

	snprintf(name, sizeof name, "span-L%d-k%d", spans, depth);
	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_ptr_list(r.seg, spans + 1);
	if (!list.data) {
		bad(name);
		capn_free(&c);
		return;
	}
	for (i = 0; i < spans; i++) {
		capn_ptr s = capn_new_struct(r.seg, 8, 0);

		if (!s.data || capn_setp(list, i, s)) {
			bad(name);
			capn_free(&c);
			return;
		}
		memset(s.data, 0xa5, 8);
	}
	prev = capn_new_struct(r.seg, 0, 2);
	for (i = 1; i < depth; i++) {
		capn_ptr node = capn_new_struct(r.seg, 0, 2);

		if (!node.data || !prev.data || capn_setp(node, 0, prev) ||
		    capn_setp(node, 1, prev)) {
			bad(name);
			capn_free(&c);
			return;
		}
		prev = node;
	}
	if (!prev.data || capn_setp(list, spans, prev) || capn_setp(r, 0, list)) {
		bad(name);
		capn_free(&c);
		return;
	}
	if (row_enter(name)) {
		capn_free(&c);
		return;
	}
	rc = capn_setp(r, 0, qnul());
	row_leave();
	if (rc || count_byte(&c, 0xa5) || !span_image(&c, spans, depth))
		bad(name);
	capn_free(&c);
}

static void spare_row(int obj, int extra, int child, int want, size_t wantlen,
		uint64_t w0)
{
	struct capn c, sc;
	struct capn_segment seg;
	char buf[9000];
	char img[32];
	capn_ptr root, src, kid;
	int rc;
	char name[48];

	snprintf(name, sizeof name, "spare-%d-%d-%d", obj, extra, child);
	memset(&c, 0, sizeof c);
	memset(buf, 0xa5, sizeof buf);
	qwr(buf, 0x0001000100000000ull);
	qwr(buf + 8, 0xa5a5a5a5a5a5a5a5ull);
	qwr(buf + 16, 0x0000000100000000ull);
	qwr(buf + 24, 0x1111111111111111ull);
	memcpy(img, buf, 32);
	memset(&seg, 0, sizeof seg);
	seg.data = buf;
	seg.len = 32;
	seg.cap = 32 + (size_t) extra;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = buf;
	root.ptrs = 1;
	capn_init_malloc(&sc);
	if (child) {
		src = capn_new_struct(capn_root(&sc).seg, 0, 1);
		kid = capn_new_struct(src.seg, 8000, 0);
		if (!src.data || !kid.data) {
			bad(name);
			capn_free(&sc);
			return;
		}
		memset(kid.data, 0xa5, 8000);
		if (capn_setp(src, 0, kid)) {
			bad(name);
			capn_free(&sc);
			return;
		}
	} else {
		src = capn_new_struct(capn_root(&sc).seg, obj, 0);
		if (!src.data) {
			bad(name);
			capn_free(&sc);
			return;
		}
		if (obj)
			memset(src.data, 0x22, (size_t) obj);
	}
	rc = capn_setp(root, 0, src);
	if (rc != want || (want < 0 && memcmp(buf, img, 32)) ||
	    (want == 0 && (seg.len != wantlen || qrd(buf) != w0)))
		bad(name);
	capn_free(&sc);
}

static void ovf_row(int datasz, int len)
{
	struct capn dc, sc;
	struct capn_segment seg;
	char buf[64];
	char img[32];
	capn_ptr root, src;
	int rc;
	char name[48];

	snprintf(name, sizeof name, "ovf-%d-%d", datasz, len);
	memset(buf, 0xa5, sizeof buf);
	qwr(buf, 0x0001000100000000ull);
	qwr(buf + 8, 0xa5a5a5a5a5a5a5a5ull);
	qwr(buf + 16, 0x0000000100000000ull);
	qwr(buf + 24, 0x1111111111111111ull);
	memcpy(img, buf, 32);
	memset(&dc, 0, sizeof dc);
	memset(&seg, 0, sizeof seg);
	seg.data = buf;
	seg.len = 32;
	seg.cap = 32;
	capn_append_segment(&dc, &seg);
	dc.segnum = 1;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = buf;
	root.ptrs = 1;
	capn_init_malloc(&sc);
	memset(&src, 0, sizeof src);
	src.type = CAPN_LIST;
	src.seg = capn_root(&sc).seg;
	src.data = capn_root(&sc).data;
	src.datasz = datasz;
	src.len = len;
	rc = capn_setp(root, 0, src);
	if (rc == 0 || memcmp(buf, img, 32))
		bad(name);
	capn_free(&sc);
}

static void seglen_row(size_t words, int want)
{
	struct capn c;
	struct capn_segment seg;
	char buf[32];
	char img[32];
	capn_ptr root;
	int rc;
	char name[40];

	snprintf(name, sizeof name, "seglen-%zu", words);
	memset(buf, 0xa5, sizeof buf);
	qwr(buf, 0x0001000000000000ull);
	qwr(buf + 8, 0x0001000000000000ull);
	qwr(buf + 16, 0x0001000000000000ull);
	qwr(buf + 24, 0);
	memcpy(img, buf, 32);
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	seg.data = buf;
	seg.len = words * 8u;
	seg.cap = seg.len;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = buf;
	root.ptrs = 1;
	rc = (capn_setp)(root, 0, qnul());
	if (rc != want)
		bad(name);
	else if (want < 0 && memcmp(buf, img, 32))
		bad(name);
	else if (want == 0 && (qrd(buf) || qrd(buf + 8) || qrd(buf + 16)))
		bad(name);
}

/* 65536 elements of 32768 pointers. The product is past 2^29-2 words.
 * 1.4.0 faults with signal 11 and does not store.
 */
static void comp_huge_row(void)
{
	uint64_t in[4];

	in[0] = 0x1700000001ull;
	in[1] = 0x8000000000040000ull;
	in[2] = 0;
	in[3] = 0;
	words_row("comp-huge", in, in, 4, -1);
}

/* The composite element starts past this 16-byte segment.
 * 1.4.0 faults with signal 11 and does not store.
 */
static void comp_short_row(void)
{
	uint64_t in[2];

	in[0] = lp(0, 7, 1);
	in[1] = sp(2, 0, 1);
	words_row("comp-short", in, in, 2, -1);
}

/* The composite tag is a list pointer.
 * 1.4.0 throws and does not store.
 */
static void comp_tag_row(void)
{
	uint64_t in[2];

	in[0] = lp(0, 7, 2);
	in[1] = lp(0, 2, 1);
	words_row("comp-tag-list", in, in, 2, -1);
}

/* Pointer list of 10, in a 2-word segment. Word 1 is zero.
 * 1.4.0 faults with signal 11 and does not store.
 */
static void ptrlist_past_row(void)
{
	uint64_t in[2];

	in[0] = lp(0, 6, 10);
	in[1] = 0;
	words_row("ptrlist-past", in, in, 2, -1);
}

/* Byte list of 100, in a 2-word segment. Word 1 is the pad byte.
 * Develop clears the pointer and keeps word 1. 1.4.0 faults
 * with signal 11 on a guard page and does not store.
 */
static void byte_past_row(void)
{
	uint64_t in[2], exp[2];

	in[0] = lp(0, 2, 100);
	in[1] = 0xababababababababull;
	exp[0] = 0;
	exp[1] = in[1];
	words_row("byte-past", in, exp, 2, 0);
}

/* Offset -2, one pointer, in a 2-word segment. Word 1 is zero.
 * 1.4.0 faults with signal 11 before the segment starts.
 */
static void neg_off_row(void)
{
	uint64_t in[2];

	in[0] = spu(-2, 0, 1);
	in[1] = 0;
	words_row("neg-off", in, in, 2, -1);
}

/* Double-far into a segment of length 0. The tag is a zero-size struct.
 * 1.4.0 returns and clears the pad and the root. The tail bytes stay.
 */
static void dfar_empty_row(void)
{
	struct capn c;
	struct capn_segment s0, s1, s2;
	char b0[16], b1[24];
	capn_ptr z;
	int rc;

	memset(b0, 0x11, sizeof b0);
	memset(b1, 0x22, sizeof b1);
	put_word(b0, 0x0000000100000006ull);
	put_word(b1, 0x0000000200000002ull);
	put_word(b1 + 8, 0);
	memset(&c, 0, sizeof c);
	memset(&s0, 0, sizeof s0);
	memset(&s1, 0, sizeof s1);
	memset(&s2, 0, sizeof s2);
	s0.data = b0;
	s0.len = 8;
	s0.cap = sizeof b0;
	s1.data = b1;
	s1.len = 16;
	s1.cap = sizeof b1;
	s2.data = NULL;
	s2.len = 0;
	s2.cap = 0;
	capn_append_segment(&c, &s0);
	capn_append_segment(&c, &s1);
	capn_append_segment(&c, &s2);
	memset(&z, 0, sizeof z);
	rc = capn_setp(capn_root(&c), 0, z);
	if (rc != 0 || get_word(b0) || get_word(b1) || get_word(b1 + 8))
		bad("dfar-empty");
	if ((unsigned char) b0[8] != 0x11 || (unsigned char) b1[16] != 0x22)
		bad("dfar-empty");
}

/* One data word into a segment of length 0.
 * 1.4.0 signals and does not store. The three words stay.
 */
static void dfar_one_row(void)
{
	struct capn c;
	struct capn_segment s0, s1, s2;
	char b0[16], b1[24], img0[16], img1[24];
	capn_ptr z;
	int rc;

	memset(b0, 0x11, sizeof b0);
	memset(b1, 0x22, sizeof b1);
	put_word(b0, 0x0000000100000006ull);
	put_word(b1, 0x0000000200000002ull);
	put_word(b1 + 8, 0x0000000100000000ull);
	memcpy(img0, b0, sizeof b0);
	memcpy(img1, b1, sizeof b1);
	memset(&c, 0, sizeof c);
	memset(&s0, 0, sizeof s0);
	memset(&s1, 0, sizeof s1);
	memset(&s2, 0, sizeof s2);
	s0.data = b0;
	s0.len = 8;
	s0.cap = sizeof b0;
	s1.data = b1;
	s1.len = 16;
	s1.cap = sizeof b1;
	s2.data = NULL;
	s2.len = 0;
	s2.cap = 0;
	capn_append_segment(&c, &s0);
	capn_append_segment(&c, &s1);
	capn_append_segment(&c, &s2);
	memset(&z, 0, sizeof z);
	rc = capn_setp(capn_root(&c), 0, z);
	if (rc != -1 || memcmp(b0, img0, sizeof b0) ||
	    memcmp(b1, img1, sizeof b1))
		bad("dfar-one");
}

/* Double-far landing. len is the segment length. The buffer is
 * longer, so the words at and past that length are visible.
 * plant_at replaces one of those words, or -1 leaves hex 33.
 * The clear returns 0. The pad and the root become 0.
 * Every byte of the landing buffer stays, including a word that
 * 1.4.0 zeroes when the tag has a size.
 */
static void dfar_past_row(const char *name, uint64_t far, uint64_t tag,
		size_t len, int plant_at, uint64_t plant)
{
	struct capn c;
	struct capn_segment s0, s1, s2;
	char b0[16], b1[24], b2[64];
	char img2[64];
	capn_ptr z;
	int rc;

	memset(b0, 0x11, sizeof b0);
	memset(b1, 0x22, sizeof b1);
	memset(b2, 0x33, sizeof b2);
	if (plant_at >= 0)
		put_word(b2 + plant_at * 8, plant);
	memcpy(img2, b2, sizeof b2);
	put_word(b0, 0x0000000100000006ull);
	put_word(b1, far);
	put_word(b1 + 8, tag);
	memset(&c, 0, sizeof c);
	memset(&s0, 0, sizeof s0);
	memset(&s1, 0, sizeof s1);
	memset(&s2, 0, sizeof s2);
	s0.data = b0;
	s0.len = 8;
	s0.cap = sizeof b0;
	s1.data = b1;
	s1.len = 16;
	s1.cap = sizeof b1;
	s2.data = b2;
	s2.len = len;
	s2.cap = sizeof b2;
	capn_append_segment(&c, &s0);
	capn_append_segment(&c, &s1);
	capn_append_segment(&c, &s2);
	memset(&z, 0, sizeof z);
	rc = capn_setp(capn_root(&c), 0, z);
	if (rc != 0 || get_word(b0) || get_word(b1) || get_word(b1 + 8))
		bad(name);
	if (memcmp(b2, img2, sizeof b2))
		bad(name);
	if ((unsigned char) b0[8] != 0x11 || (unsigned char) b1[16] != 0x22)
		bad(name);
}

/* len/8 fits in 29 bits, and len itself is past INT64_MAX.
 * On a 64-bit size_t the word count is also past 2^29-1.
 * 1.4.0 throws and does not store.
 */
static void seglen_i64_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char buf[32];
	char img[32];
	capn_ptr root;
	int rc;

	memset(buf, 0xa5, sizeof buf);
	qwr(buf, 0x0001000000000000ull);
	qwr(buf + 8, 0x0001000000000000ull);
	qwr(buf + 16, 0x0001000000000000ull);
	qwr(buf + 24, 0);
	memcpy(img, buf, 32);
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	seg.data = buf;
	seg.len = (size_t) INT64_MAX + 1u;
	seg.cap = seg.len;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = buf;
	root.ptrs = 1;
	rc = (capn_setp)(root, 0, qnul());
	if (rc != -1 || memcmp(buf, img, 32))
		bad("seglen-i64");
}

/* A clear whose data pointer is the errno cell still returns 0.
 * Restoring the cell keeps the process errno intact.
 */
static void errno_cell_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char *cell = (char *) &errno;
	char saved[8];
	capn_ptr root;
	int rc;

	memcpy(saved, cell, 8);
	qwr(cell, 1);
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	seg.data = cell;
	seg.len = 8;
	seg.cap = 8;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = cell;
	root.ptrs = 1;
	rc = capn_setp(root, 0, qnul());
	memcpy(cell, saved, 8);
	if (rc)
		bad("errno-cell");
}

static int word_chg(const char *a, const char *b, size_t n)
{
	size_t i, c = 0;

	for (i = 0; i + 8 <= n; i += 8)
		if (memcmp(a + i, b + i, 8))
			c++;
	return (int) c;
}

/* Pointer list of overlapped structs. The covered word is a far to byte 0. */
static void olist_row(int n, int want_ch, uint64_t want_hash)
{
	size_t words = (size_t) (6 * n + 1);
	size_t bytes = words * 8u;
	char *b = (char *) calloc(1, bytes);
	char *snap;
	char name[32];
	struct capn c;
	struct capn_segment seg;
	int i, rc;
	struct timespec a, t;
	double us;

	snprintf(name, sizeof name, "olist-%d", n);
	if (!b) {
		bad(name);
		return;
	}
	snap = (char *) malloc(bytes);
	if (!snap) {
		free(b);
		bad(name);
		return;
	}
	put_word(b, lp(0, 6, n));
	for (i = 0; i < n; i++) {
		size_t p = (size_t) (1 + i);
		size_t s = (size_t) (n + 1 + 5 * i);
		int off = (int) s - (int) p - 1;

		put_word(b + p * 8, spu(off, 0, 2));
		put_word(b + s * 8, sp(0, 4, 0));
		put_word(b + (s + 1) * 8, fp(0, 0, 0));
	}
	memcpy(snap, b, bytes);
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	seg.data = b;
	seg.cap = bytes;
	seg.len = bytes;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	seg.len = bytes;
	if (row_enter(name)) {
		capn_free(&c);
		free(snap);
		free(b);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	rc = capn_setp(capn_root(&c), 0, qnul());
	clock_gettime(CLOCK_MONOTONIC, &t);
	row_leave();
	us = (double) (t.tv_sec - a.tv_sec) * 1e6 +
		(double) (t.tv_nsec - a.tv_nsec) / 1e3;
	if (rc || word_chg(snap, b, bytes) != want_ch ||
	    seg_fnv(&c) != want_hash || (!ZERO_ASAN && us > 100000.0))
		bad(name);
	capn_free(&c);
	free(snap);
	free(b);
}

/* Two double-far slots share one landing. The pad's far names the next struct. */
static void mladder_row(int n, int want_ch, uint64_t want_hash)
{
	size_t words = (size_t) (4 * n - 1);
	size_t bytes = words * 8u;
	char *b = (char *) calloc(1, bytes);
	char *snap;
	char name[32];
	struct capn c;
	struct capn_segment seg;
	int i, rc;
	struct timespec a, t;
	double us;

	snprintf(name, sizeof name, "mladder-%d", n);
	if (!b) {
		bad(name);
		return;
	}
	snap = (char *) malloc(bytes);
	if (!snap) {
		free(b);
		bad(name);
		return;
	}
	for (i = 0; i < n - 1; i++) {
		size_t base = (size_t) i * 4u;

		put_word(b + base * 8, sp(0, 0, 2));
		put_word(b + (base + 1) * 8, fp(0, (int) ((base + 3) * 8), 1));
		put_word(b + (base + 2) * 8, fp(0, (int) ((base + 3) * 8), 1));
		put_word(b + (base + 3) * 8, fp(0, (int) ((base + 5) * 8), 0));
	}
	put_word(b + (size_t) (n - 1) * 4u * 8u, sp(0, 0, 2));
	memcpy(snap, b, bytes);
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	seg.data = b;
	seg.cap = bytes;
	seg.len = bytes;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	seg.len = bytes;
	if (row_enter(name)) {
		capn_free(&c);
		free(snap);
		free(b);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	rc = capn_setp(capn_root(&c), 0, qnul());
	clock_gettime(CLOCK_MONOTONIC, &t);
	row_leave();
	us = (double) (t.tv_sec - a.tv_sec) * 1e6 +
		(double) (t.tv_nsec - a.tv_nsec) / 1e3;
	if (rc || word_chg(snap, b, bytes) != want_ch ||
	    seg_fnv(&c) != want_hash || (!ZERO_ASAN && us > 100000.0))
		bad(name);
	capn_free(&c);
	free(snap);
	free(b);
}

/* A zero far pad whose landing was already cleared. */
static void share_cover_row(void)
{
	uint64_t in[8], exp[8];

	in[0] = 0x0002000000000000ull;
	in[1] = 0x0000000100000008ull;
	in[2] = 0x0000000000000026ull;
	in[3] = 0;
	in[4] = 0;
	in[5] = 0x0000000100000000ull;
	in[6] = 0xbbbbbbbbbbbbbbbbull;
	in[7] = 0;
	exp[0] = 0;
	exp[1] = 0;
	exp[2] = 0;
	exp[3] = 0;
	exp[4] = 0;
	exp[5] = 0;
	exp[6] = 0xbbbbbbbbbbbbbbbbull;
	exp[7] = 0;
	words_row("share-cover", in, exp, 8, 0);
}

static capn_ptr spare_src(struct capn *sc)
{
	capn_ptr src, kid;

	src = capn_new_struct(capn_root(sc).seg, 0, 1);
	kid = capn_new_struct(src.seg, 8, 0);
	if (kid.data)
		memset(kid.data, 0x22, 8);
	capn_setp(src, 0, kid);
	return src;
}

/* Composite element with 8 spare bytes. The child is written in place. */
static void comp_spare_row(int create)
{
	struct capn c, sc;
	struct capn_segment seg, *s;
	char buf[64];
	capn_ptr list, src;
	int rc, empty = 0;
	char name[32];

	snprintf(name, sizeof name, create ? "comp-spare-create" : "comp-spare-8");
	memset(&c, 0, sizeof c);
	memset(buf, 0, sizeof buf);
	qwr(buf + 8, 0x0001000000000004ull);
	qwr(buf + 16, 0x0000000100000000ull);
	qwr(buf + 24, 0xa5a5a5a5a5a5a5a5ull);
	memset(&seg, 0, sizeof seg);
	seg.data = buf;
	seg.len = 32;
	seg.cap = 40;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	if (create)
		capn_init_malloc(&c);
	capn_init_malloc(&sc);
	src = spare_src(&sc);
	memset(&list, 0, sizeof list);
	list.type = CAPN_LIST;
	list.is_composite_list = 1;
	list.datasz = 0;
	list.ptrs = 1;
	list.len = 1;
	list.data = buf + 16;
	list.seg = &seg;
	if (row_enter(name)) {
		capn_free(&sc);
		if (create)
			capn_free(&c);
		return;
	}
	rc = capn_setp(list, 0, src);
	row_leave();
	for (s = c.seglist; s; s = s->next)
		if (s->len == 0)
			empty = 1;
	if (rc || empty || seg.len != 40 ||
	    get_word(buf + 16) != 0x0000000100000004ull ||
	    get_word(buf + 32) != 0x2222222222222222ull)
		bad(name);
	capn_free(&sc);
	if (create)
		capn_free(&c);
}

/* A list element whose body starts past the segment still takes a replacement. */
static void list_out_row(void)
{
	struct capn c, sc;
	struct capn_segment seg;
	char buf[32];
	capn_ptr list, src;
	int rc;

	memset(&c, 0, sizeof c);
	memset(buf, 0, sizeof buf);
	put_word(buf + 8, sp(4, 1, 0));
	memset(&seg, 0, sizeof seg);
	seg.data = buf;
	seg.len = 24;
	seg.cap = 24;
	capn_append_segment(&c, &seg);
	c.segnum = 1;
	capn_init_malloc(&sc);
	src = capn_new_struct(capn_root(&sc).seg, 0, 0);
	memset(&list, 0, sizeof list);
	list.type = CAPN_LIST;
	list.is_composite_list = 1;
	list.datasz = 0;
	list.ptrs = 1;
	list.len = 1;
	list.data = buf + 8;
	list.seg = &seg;
	if (row_enter("list-el-out")) {
		capn_free(&sc);
		return;
	}
	rc = capn_setp(list, 0, src);
	row_leave();
	if (rc || get_word(buf + 8) == sp(4, 1, 0))
		bad("list-el-out");
	capn_free(&sc);
}

/* A full segment plus a second segment. 8 spare bytes must not zero first. */
static void far_spare_row(int room, int want)
{
	struct capn c, sc;
	struct capn_segment a, b;
	char abuf[32], bbuf[32], img[32];
	capn_ptr root, src;
	int rc;
	char name[32];

	snprintf(name, sizeof name, "far-spare-%d", room);
	memset(abuf, 0x5a, sizeof abuf);
	memset(bbuf, 0x5a, sizeof bbuf);
	qwr(abuf, 0x0001000100000000ull);
	qwr(abuf + 8, 0xa5a5a5a5a5a5a5a5ull);
	qwr(abuf + 16, 0x0000000100000000ull);
	qwr(abuf + 24, 0x1111111111111111ull);
	memcpy(img, abuf, 32);
	memset(&c, 0, sizeof c);
	memset(&a, 0, sizeof a);
	memset(&b, 0, sizeof b);
	a.data = abuf;
	a.len = 32;
	a.cap = 32;
	b.data = bbuf;
	b.len = 0;
	b.cap = (size_t) room;
	capn_append_segment(&c, &a);
	capn_append_segment(&c, &b);
	c.segnum = 2;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &a;
	root.data = abuf;
	root.ptrs = 1;
	capn_init_malloc(&sc);
	src = capn_new_struct(capn_root(&sc).seg, 8, 0);
	if (src.data)
		memset(src.data, 0x22, 8);
	if (row_enter(name)) {
		capn_free(&sc);
		return;
	}
	rc = capn_setp(root, 0, src);
	row_leave();
	if (rc != want)
		bad(name);
	else if (want != 0 && memcmp(abuf, img, 32))
		bad(name);
	else if (want == 0 && (get_word(abuf) != 0x0000000100000002ull ||
			       get_word(bbuf) != 0x0000000100000000ull ||
			       get_word(bbuf + 8) != 0x2222222222222222ull))
		bad(name);
	capn_free(&sc);
}

static int shape_words(char *b, const char *kind, int n)
{
	int i;

	if (!strcmp(kind, "tri")) {
		put_word(b, lp(0, 6, n));
		for (i = 0; i < n; i++) {
			int el = 1 + i;
			int st = 1 + n + 6 * i;
			int off = st - el - 1;
			int j;

			put_word(b + (size_t) el * 8, spu(off, 0, 3));
			for (j = 0; j < 3; j++) {
				put_word(b + (size_t) (st + j) * 8, sp(2, 1, 0));
				put_word(b + (size_t) (st + 3 + j) * 8,
					0xa5a5a5a5a5a5a5a5ull);
			}
		}
		return 1 + 7 * n;
	}
	if (!strcmp(kind, "nest")) {
		put_word(b, lp(0, 6, n));
		for (i = 0; i < n; i++) {
			int el = 1 + i;
			int base = 1 + n + 5 * i;
			int off = base - el - 1;

			put_word(b + (size_t) el * 8, spu(off, 0, 1));
			put_word(b + (size_t) base * 8, lp(0, 6, 2));
			put_word(b + (size_t) (base + 1) * 8, sp(1, 1, 0));
			put_word(b + (size_t) (base + 2) * 8, sp(1, 1, 0));
			put_word(b + (size_t) (base + 3) * 8,
				0xa5a5a5a5a5a5a5a5ull);
			put_word(b + (size_t) (base + 4) * 8,
				0xa5a5a5a5a5a5a5a5ull);
		}
		return 1 + 6 * n;
	}
	if (!strcmp(kind, "far")) {
		put_word(b, fp(0, 8, 0));
		put_word(b + 8, lp(0, 6, n));
		for (i = 0; i < n; i++) {
			int el = 2 + i;
			int st = 2 + n + 2 * i;
			int off = st - el - 1;

			put_word(b + (size_t) el * 8, spu(off, 0, 1));
			put_word(b + (size_t) st * 8, sp(0, 1, 0));
			put_word(b + (size_t) (st + 1) * 8,
				0xa5a5a5a5a5a5a5a5ull);
		}
		return 2 + 3 * n;
	}
	if (!strcmp(kind, "comp")) {
		put_word(b, lp(0, 7, 1 + n));
		put_word(b + 8, spu(n, 0, 1));
		for (i = 0; i < n; i++) {
			put_word(b + (size_t) (2 + i) * 8, spu(n - 1, 1, 0));
			put_word(b + (size_t) (2 + n + i) * 8,
				0xa5a5a5a5a5a5a5a5ull);
		}
		return 2 + 2 * n;
	}
	put_word(b, sp(0, 0, n));
	for (i = 0; i < n; i++) {
		put_word(b + (size_t) (1 + i) * 8, spu(n - 1, 1, 0));
		put_word(b + (size_t) (1 + n + i) * 8,
			0xa5a5a5a5a5a5a5a5ull);
	}
	return 1 + 2 * n;
}

static int shape_len(const char *kind, int n)
{
	if (!strcmp(kind, "tri"))
		return 1 + 7 * n;
	if (!strcmp(kind, "nest"))
		return 1 + 6 * n;
	if (!strcmp(kind, "far"))
		return 2 + 3 * n;
	if (!strcmp(kind, "comp"))
		return 2 + 2 * n;
	return 1 + 2 * n;
}

static void shape_row(const char *name, const char *kind, int n)
{
	int words = shape_len(kind, n);
	char *b;
	struct capn c;
	struct capn_segment seg;
	int i, rc;

	if (words < 1) {
		bad(name);
		return;
	}
	b = (char *) calloc((size_t) words, 8);
	if (!b) {
		bad(name);
		return;
	}
	shape_words(b, kind, n);
	memset(&c, 0, sizeof c);
	attach(&c, &seg, b, (size_t) words * 8u);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc)
		bad(name);
	else {
		for (i = 0; i < words; i++) {
			if (get_word(b + (size_t) i * 8u)) {
				bad(name);
				break;
			}
		}
	}
	free(b);
}

/* Failing the second heap block writes nothing and adds no segment.
 */
static void shape_oom(void)
{
	struct capn c;
	unsigned char *mark = NULL;
	struct segshot shot;
	char *snap;
	size_t nb;
	int rc;

	memset(&c, 0, sizeof c);
	if (build_side40(&c, &mark) || !mark) {
		bad("shape-oom");
		capn_free(&c);
		return;
	}
	nb = snap_len(&c);
	snap = (char *) malloc(nb ? nb : 1);
	if (!snap || snap_fill(&c, snap, nb) || seg_take(&c, &shot)) {
		bad("shape-oom");
		free(snap);
		capn_free(&c);
		return;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		/* The second heap block is the allocation that fails. */
		malloc_limit = 1;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
	malloc_limit = 2;
	if (!under_vg() && (rc == 0 || !snap_same(&c, snap, nb) ||
			    !seg_meta(&c, &shot)))
		bad("shape-oom");
#else
	/* The allocator cannot be forced to fail in this build. */
	if (rc)
		bad("shape-oom");
#endif
	(void) rc;
	free(snap);
	capn_free(&c);
}

static void shape_count(void)
{
	struct capn c;
	unsigned char *mark = NULL;
	int rc;

	memset(&c, 0, sizeof c);
	if (build_side40(&c, &mark) || !mark) {
		bad("shape-alloc");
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
	if (!under_vg() && (rc || !walk_heap_ok()))
		bad("shape-alloc");
	else if (under_vg() && rc)
		bad("shape-alloc");
#else
	if (rc)
		bad("shape-alloc");
#endif
	if (mark[0])
		bad("shape-alloc");
	capn_free(&c);
}

static int page_msg(char *seg, const char *name)
{
	struct capn c;
	struct capn_segment s;
	int rc;

	memset(seg, 0x5a, 24);
	put_word(seg, sp(0, 1, 0));
	put_word(seg + 8, 0x1111111111111111ull);
	memset(&c, 0, sizeof c);
	attach(&c, &s, seg, 24);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || get_word(seg) || get_word(seg + 8) ||
	    get_word(seg + 16) != 0x5a5a5a5a5a5a5a5aull)
		bad(name);
	return rc;
}

static void page_pre(char *raw, size_t off, const char *name)
{
	struct capn c;
	struct capn_segment s;
	char img[32];
	int rc;

	memset(raw + off - 8, 0x5a, 40);
	put_word(raw + off, spu(-2, 1, 0));
	put_word(raw + off + 8, 0x1111111111111111ull);
	memcpy(img, raw + off - 8, 32);
	memset(&c, 0, sizeof c);
	attach(&c, &s, raw + off, 24);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc == 0 || memcmp(raw + off - 8, img, 32))
		bad(name);
}

static void page_out(void)
{
	long ps = sysconf(_SC_PAGESIZE);
	char *map;
	char img[8];
	struct capn c;
	struct capn_segment s;
	int rc;

	if (ps < 8) {
		bad("page-out");
		return;
	}
	map = (char *) mmap(NULL, (size_t) ps * 2u, PROT_NONE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (map == MAP_FAILED) {
		bad("page-out");
		return;
	}
	if (mprotect(map, (size_t) ps, PROT_READ | PROT_WRITE)) {
		bad("page-out");
		munmap(map, (size_t) ps * 2u);
		return;
	}
	put_word(map + ps - 8, sp(0, 1, 0));
	memcpy(img, map + ps - 8, 8);
	memset(&c, 0, sizeof c);
	attach(&c, &s, map + ps - 8, 8);
	if (row_enter("page-out")) {
		munmap(map, (size_t) ps * 2u);
		return;
	}
	rc = capn_setp(capn_root(&c), 0, nul());
	row_leave();
	if (rc == 0 || memcmp(map + ps - 8, img, 8))
		bad("page-out");
	munmap(map, (size_t) ps * 2u);
}

static void page_region(const char *name, size_t region, size_t off)
{
	long ps = sysconf(_SC_PAGESIZE);
	size_t bytes;
	char *map;

	if (ps < 8) {
		bad(name);
		return;
	}
	if (region < (size_t) ps)
		region = (size_t) ps;
	bytes = region;
	if (off + 24 > bytes)
		bytes = off + 24;
	bytes = (bytes + (size_t) ps - 1u) & ~((size_t) ps - 1u);
	map = (char *) mmap(NULL, bytes, PROT_NONE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (map == MAP_FAILED) {
		bad(name);
		return;
	}
	if (mprotect(map, bytes, PROT_READ | PROT_WRITE)) {
		bad(name);
		munmap(map, bytes);
		return;
	}
	page_msg(map + off, name);
	page_pre(map, off, name);
	munmap(map, bytes);
}

static void page_rows(void)
{
	char *raw = (char *) malloc(64u * 1024u);
	char *heap = (char *) malloc(24);

	if (!raw || !heap) {
		bad("page-malloc");
		free(raw);
		free(heap);
		return;
	}
	page_msg(raw + 8, "page-off-8");
	page_msg(raw + 24, "page-off-24");
	page_msg(raw + 4104, "page-off-4104");
	page_msg(raw + 5000, "page-off-5000");
	page_msg(heap, "page-malloc");
	page_pre(raw, 8, "page-pre-8");
	page_pre(raw, 4104, "page-pre-4104");
	page_pre(raw, 5000, "page-pre-5000");
	page_region("page-16k", 16384, 8);
	page_region("page-64k", 65536, 5000);
	page_out();
	free(heap);
	free(raw);
}

static void s_rows(void)
{
	shape_row("shape-tri-1001", "tri", 250);
	shape_row("shape-tri-5001", "tri", 1250);
	shape_row("shape-tri-20001", "tri", 5000);
	shape_row("shape-nest-1002", "nest", 334);
	shape_row("shape-nest-5001", "nest", 1667);
	shape_row("shape-nest-20001", "nest", 6667);
	shape_row("shape-far-1001", "far", 500);
	shape_row("shape-far-5001", "far", 2500);
	shape_row("shape-far-20001", "far", 10000);
	shape_row("shape-comp-1000", "comp", 999);
	shape_row("shape-comp-5000", "comp", 4999);
	shape_row("shape-comp-20000", "comp", 19999);
	shape_row("shape-fan-1000", "fan", 999);
	shape_row("shape-fan-5000", "fan", 4999);
	shape_row("shape-fan-20000", "fan", 19999);
	shape_oom();
	shape_count();
	page_rows();
}

static int seg_nz(struct capn *c)
{
	struct capn_segment *s;
	size_t i;

	for (s = c->seglist; s; s = s->next) {
		for (i = 0; i < s->len; i++) {
			if (s->data[i])
				return 1;
		}
	}
	return 0;
}

static int seg_n(struct capn *c)
{
	struct capn_segment *s;
	int n = 0;

	for (s = c->seglist; s; s = s->next)
		n++;
	return n;
}

static int build_panel(struct capn *c, int n)
{
	capn_ptr r, cur;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	cur = capn_new_struct(r.seg, 0, 2);
	if (!cur.data || capn_setp(r, 0, cur))
		return -1;
	for (i = 0; i < n; i++) {
		capn_ptr mid = capn_new_struct(cur.seg, 0, 1);
		capn_ptr leaf = capn_new_struct(cur.seg, 8, 0);
		capn_ptr nxt;

		memset(&nxt, 0, sizeof nxt);
		if (i + 1 < n)
			nxt = capn_new_struct(cur.seg, 0, 2);
		if (!mid.data || !leaf.data || (i + 1 < n && !nxt.data))
			return -1;
		if (capn_setp(mid, 0, leaf) || capn_setp(cur, 1, mid))
			return -1;
		if (capn_setp(cur, 0, i + 1 < n ? nxt : leaf))
			return -1;
		memset(leaf.data, 0xa5, 8);
		cur = nxt;
	}
	return 0;
}

static void panel_row(int n, int minseg, const char *name)
{
	struct capn c;
	int rc;

	memset(&c, 0, sizeof c);
	if (build_panel(&c, n)) {
		bad(name);
		capn_free(&c);
		return;
	}
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc || seg_nz(&c) || seg_n(&c) < minseg)
		bad(name);
	capn_free(&c);
}

struct panel_job {
	int n;
	int rc;
	int nz;
};

static void *panel_go(void *p)
{
	struct panel_job *j = p;
	struct capn c;

	memset(&c, 0, sizeof c);
	if (build_panel(&c, j->n)) {
		j->rc = 2;
		capn_free(&c);
		return NULL;
	}
	j->rc = capn_setp(capn_root(&c), 0, nul());
	j->nz = seg_nz(&c);
	capn_free(&c);
	return NULL;
}

static void panel_64k(int n, const char *name)
{
	pthread_t th;
	pthread_attr_t at;
	struct panel_job j;

	j.n = n;
	j.rc = 9;
	j.nz = 1;
	if (pthread_attr_init(&at) ||
	    pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, panel_go, &j)) {
		bad(name);
		return;
	}
	pthread_join(th, NULL);
	pthread_attr_destroy(&at);
	if (j.rc || j.nz)
		bad(name);
}

/* Nine pointer elements. Limit 2 misses the frame chunk.
 * The clear returns -1 before a store.
 */
static void span9_row(void)
{
	struct capn c;
	capn_ptr r, list, child;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	child = capn_new_struct(r.seg, 8, 0);
	list = capn_new_ptr_list(r.seg, 9);
	if (!child.data || !list.data) {
		bad("span9");
		capn_free(&c);
		return;
	}
	memset(child.data, 0xa5, 8);
	for (i = 0; i < 9; i++) {
		/* The hole keeps the node bodies apart. */
		capn_ptr hole = capn_new_struct(r.seg, 8, 0);
		capn_ptr node = capn_new_struct(r.seg, 16, 1);

		if (!hole.data || !node.data || capn_setp(node, 0, child) ||
		    capn_setp(list, i, node)) {
			bad("span9");
			capn_free(&c);
			return;
		}
		memset(node.data, 0xa5, 16);
	}
	if (capn_setp(r, 0, list)) {
		bad("span9");
		capn_free(&c);
		return;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_limit = 2;
		malloc_fail = 1;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	malloc_arm = 0;
	malloc_fail = 0;
	malloc_limit = 2;
	/* Limit 2 misses the frame chunk, so the clear does not finish. */
	if (!under_vg() && rc != -1)
		bad("span9");
#else
	if (rc)
		bad("span9");
#endif
	capn_free(&c);
}

/* A cycle returns -1.
 * Every block the clear allocated is freed.
 */
static void span_leak_row(void)
{
	struct capn c;
	capn_ptr r, list, nodes[33];
	int i, rc;
#if !ZERO_ASAN
	int live;
#endif

	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_ptr_list(r.seg, 34);
	if (!list.data) {
		bad("span-leak");
		capn_free(&c);
		return;
	}
	for (i = 0; i < 33; i++) {
		capn_ptr gap = capn_new_struct(r.seg, 8, 0);

		nodes[i] = capn_new_struct(r.seg, 8, 1);
		if (!gap.data || !nodes[i].data || capn_setp(list, i, nodes[i])) {
			bad("span-leak");
			capn_free(&c);
			return;
		}
		memset(nodes[i].data, 0xa5, 8);
	}
	if (capn_setp(list, 33, r) || capn_setp(r, 0, list)) {
		bad("span-leak");
		capn_free(&c);
		return;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		live_blocks = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_setp(r, 0, nul());
#if !ZERO_ASAN
	live = live_blocks;
	malloc_arm = 0;
	if (!under_vg() && (rc == 0 || live))
		bad("span-leak");
#else
	if (rc == 0)
		bad("span-leak");
#endif
	capn_free(&c);
}

/* The list's second word is the only word of the first struct.
 * A covered read of that word is zero. The clear succeeds.
 */
static void cover_row(void)
{
	char *b = (char *) calloc(8, 8);
	struct capn c;
	struct capn_segment seg;
	capn_ptr r, z;
	int rc;

	if (!b) {
		bad("cover-word");
		return;
	}
	memset(b, 0xa5, 64);
	put_word(b, lp(0, 6, 2));
	put_word(b + 8, sp(0, 1, 0));
	put_word(b + 16, sp(100, 1, 0));
	capn_init_malloc(&c);
	attach(&c, &seg, b, 64);
	seg.len = 64;
	memset(&r, 0, sizeof r);
	memset(&z, 0, sizeof z);
	r.type = CAPN_STRUCT;
	r.seg = &seg;
	r.data = b;
	r.ptrs = 1;
	rc = capn_setp(r, 0, z);
	if (rc || get_word(b + 16))
		bad("cover-word");
	capn_free(&c);
	free(b);
}

/* The word before a double-far landing is cleared by the seal.
 */
static void seal_pad_row(void)
{
	enum { W = 16 };
	char *b = (char *) calloc(W, 8);
	struct capn c;
	struct capn_segment seg;
	capn_ptr r, z;
	int rc;

	if (!b) {
		bad("seal-pad");
		return;
	}
	memset(b, 0xa5, (size_t) W * 8u);
	put_word(b, sp(0, 0, 2));
	put_word(b + 8, fp(0, 48, 1));
	put_word(b + 16, sp(8, 1, 0));
	put_word(b + 48, fp(0, 72, 0));
	put_word(b + 56, lp(0, 6, 1));
	put_word(b + 64, 0);
	put_word(b + 72, sp(0, 1, 0));
	put_word(b + 88, 0);
	capn_init_malloc(&c);
	attach(&c, &seg, b, (size_t) W * 8u);
	seg.len = (size_t) W * 8u;
	memset(&r, 0, sizeof r);
	memset(&z, 0, sizeof z);
	r.type = CAPN_STRUCT;
	r.seg = &seg;
	r.data = b;
	r.ptrs = 1;
	rc = capn_setp(r, 0, z);
	if (rc || get_word(b + 48))
		bad("seal-pad");
	capn_free(&c);
	free(b);
}

/* An empty root word is stored with no heap block.
 */
static void set_root_row(void)
{
	struct capn c;
	capn_ptr z;
	int rc;

	capn_init_malloc(&c);
	(void) capn_root(&c);
	memset(&z, 0, sizeof z);
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#endif
	rc = capn_set_root(&c, z);
#if !ZERO_ASAN
	malloc_arm = 0;
	if (!under_vg() && (rc || malloc_calls))
		bad("set-root");
#else
	if (rc)
		bad("set-root");
#endif
	capn_free(&c);
}

/* Both slots name the same child. The chain crosses one segment.
 * The bottom pointer names an empty struct, so the walk cannot stop
 * on a null slot.
 */
static void land_dia_row(void)
{
	struct capn c;
	capn_ptr r, child, empty;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	empty = capn_new_struct(r.seg, 0, 0);
	child = capn_new_struct(r.seg, 0, 1);
	if (!child.data || capn_setp(child, 0, empty)) {
		bad("land-dia");
		capn_free(&c);
		return;
	}
	for (i = 0; i < 250; i++) {
		capn_ptr node = capn_new_struct(r.seg, 0, 2);

		if (!node.data || capn_setp(node, 0, child) ||
		    capn_setp(node, 1, child)) {
			bad("land-dia");
			capn_free(&c);
			return;
		}
		child = node;
	}
	if (capn_setp(r, 0, child)) {
		bad("land-dia");
		capn_free(&c);
		return;
	}
	rc = capn_setp(r, 0, nul());
	if (rc || seg_n(&c) < 2 || seg_nz(&c))
		bad("land-dia");
	capn_free(&c);
}

/* A step of twelve words stays iterative on a 64 KiB stack.
 * The pad between the pointer and the next struct stays.
 */
static void plant_mid_row(void)
{
	pid_t pid;
	int st;

	pid = fork();
	if (pid < 0) {
		bad("plant-mid");
		return;
	}
	if (!pid) {
		enum { N = 800, STRIDE = 12 };
		size_t words = (size_t) N * STRIDE + 4;
		char *b = (char *) calloc(words, 8);
		struct capn c;
		struct capn_segment seg;
		capn_ptr r, z;
		struct rlimit rl;
		int i, rc;

		rl.rlim_cur = 64 * 1024;
		rl.rlim_max = 64 * 1024;
		if (!b || setrlimit(RLIMIT_STACK, &rl))
			_exit(1);
		memset(b, 0x5a, words * 8u);
		for (i = 0; i < N - 1; i++) {
			int at = i * STRIDE;

			put_word(b + at * 8, sp(0, 0, 1));
			put_word(b + (at + 1) * 8, spu(STRIDE - 2, 0, 1));
		}
		put_word(b + (N - 1) * STRIDE * 8, sp(0, 1, 0));
		put_word(b + ((N - 1) * STRIDE + 1) * 8,
			0x2222222222222222ull);
		memset(&c, 0, sizeof c);
		attach(&c, &seg, b, words * 8u);
		seg.len = words * 8u;
		memset(&r, 0, sizeof r);
		memset(&z, 0, sizeof z);
		r.type = CAPN_STRUCT;
		r.seg = &seg;
		r.data = b;
		r.ptrs = 1;
		rc = capn_setp(r, 0, z);
		if (rc || get_word(b + ((N - 1) * STRIDE + 1) * 8) ||
		    get_word(b + 16) != 0x5a5a5a5a5a5a5a5aull)
			_exit(1);
		capn_free(&c);
		free(b);
		_exit(0);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st))
		bad("plant-mid");
}

/* A covered word in one segment must not hide the same index in another.
 */
static void seg_hit_row(void)
{
	char *a = (char *) calloc(16, 8);
	char *b = (char *) calloc(16, 8);
	struct capn c;
	struct capn_segment s0, s1;
	capn_ptr r, z;
	int rc;

	if (!a || !b) {
		bad("seg-hit");
		free(a);
		free(b);
		return;
	}
	memset(a, 0xa5, 128);
	memset(b, 0xa5, 128);
	put_word(a, lp(0, 6, 2));
	put_word(a + 8, sp(5, 1, 0));
	put_word(a + 16, fp(1, 48, 0));
	put_word(b + 48, sp(0, 0, 1));
	put_word(b + 56, sp(100, 1, 0));
	memset(&c, 0, sizeof c);
	memset(&s0, 0, sizeof s0);
	memset(&s1, 0, sizeof s1);
	s0.data = a;
	s0.len = 128;
	s0.cap = 128;
	s0.id = 0;
	s1.data = b;
	s1.len = 128;
	s1.cap = 128;
	s1.id = 1;
	capn_append_segment(&c, &s0);
	capn_append_segment(&c, &s1);
	c.segnum = 2;
	memset(&r, 0, sizeof r);
	memset(&z, 0, sizeof z);
	r.type = CAPN_STRUCT;
	r.seg = &s0;
	r.data = a;
	r.ptrs = 1;
	rc = capn_setp(r, 0, z);
	/* The first element's data is stored before the far landing fails. */
	if (rc != -1 || get_word(a + 56) != 0)
		bad("seg-hit");
	capn_free(&c);
	free(a);
	free(b);
}

static void cross_row(void)
{
	struct capn c;
	capn_ptr r, list;
	int i, rc;

	capn_init_malloc(&c);
	r = capn_root(&c);
	list = capn_new_ptr_list(r.seg, 400);
	if (!list.data) {
		bad("cross-400");
		capn_free(&c);
		return;
	}
	for (i = 0; i < 400; i++) {
		capn_ptr s = capn_new_struct(list.seg, 8, 0);

		if (!s.data || capn_setp(list, i, s)) {
			bad("cross-400");
			capn_free(&c);
			return;
		}
		memset(s.data, 0xa5, 8);
	}
	if (capn_setp(r, 0, list)) {
		bad("cross-400");
		capn_free(&c);
		return;
	}
	rc = capn_setp(r, 0, nul());
	if (rc || count_byte(&c, 0xa5) || seg_n(&c) < 2)
		bad("cross-400");
	capn_free(&c);
}

/* A segment can hold sz more bytes. */
static int seg_room(struct capn_segment *s, size_t sz)
{
	return s && s->len <= s->cap && sz <= s->cap - s->len;
}

/* Both slots name one child. The bottom slot is an empty pointer.
 * The clear finishes at every depth and the bytes match 1.4.0.
 * new_data walks from the head. Full segments stay behind the cursor,
 * and the walk starts at the first segment that still has room.
 */
static int build_dia1(struct capn *c, int n)
{
	capn_ptr r, child;
	struct capn_segment *scan;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	child = capn_new_struct(r.seg, 0, 1);
	if (!child.data)
		return -1;
	scan = c->seglist;
	for (i = 0; i < n; i++) {
		capn_ptr node;
		struct capn_segment *saved;

		if (seg_room(r.seg, 16)) {
			node = capn_new_struct(r.seg, 0, 2);
		} else {
			while (scan && !seg_room(scan, 24))
				scan = scan->next;
			saved = c->seglist;
			c->seglist = scan;
			node = capn_new_struct(r.seg, 0, 2);
			c->seglist = saved;
			if (!scan && node.seg)
				scan = node.seg;
		}
		if (!node.data || capn_setp(node, 0, child) ||
		    capn_setp(node, 1, child))
			return -1;
		child = node;
	}
	return capn_setp(r, 0, child);
}

static uint64_t dia1_hash(int n)
{
	switch (n) {
	case 250: return 0x12cb764b3b633c0dull;
	case 251: return 0x0c469fc8672a8907ull;
	case 1000: return 0x8295d034dc018d0dull;
	case 100000: return 0x4848eaf128941efdull;
	case 1000000: return 0x2c1c2b0b69cf86e5ull;
	default: return 1;
	}
}

static void dia1_row(int n)
{
	struct capn c;
	struct timespec a, b;
	int rc;
	double us;
	char name[32];

	snprintf(name, sizeof name, "dia1-%d", n);
	memset(&c, 0, sizeof c);
	if (build_dia1(&c, n)) {
		bad(name);
		capn_free(&c);
		return;
	}
	if (row_enter(name)) {
		capn_free(&c);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	rc = capn_setp(capn_root(&c), 0, nul());
	clock_gettime(CLOCK_MONOTONIC, &b);
	row_leave();
	us = (double) (b.tv_sec - a.tv_sec) * 1e6 +
		(double) (b.tv_nsec - a.tv_nsec) / 1e3;
	if (rc || image_hash(&c) != dia1_hash(n) ||
	    (!ZERO_ASAN && us > 2000000.0))
		bad(name);
	capn_free(&c);
}

struct dia1_job {
	int n;
	int rc;
	uint64_t hash;
};

static void *dia1_go(void *p)
{
	struct dia1_job *j = p;
	struct capn c;

	memset(&c, 0, sizeof c);
	if (build_dia1(&c, j->n)) {
		j->rc = 2;
		capn_free(&c);
		return NULL;
	}
	j->rc = capn_setp(capn_root(&c), 0, nul());
	j->hash = image_hash(&c);
	capn_free(&c);
	return NULL;
}

static void dia1_64k(int n)
{
	pthread_t th;
	pthread_attr_t at;
	struct dia1_job j;
	char name[40];

	snprintf(name, sizeof name, "dia1-%d-64k", n);
	j.n = n;
	j.rc = 9;
	j.hash = 1;
	if (pthread_attr_init(&at) ||
	    pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, dia1_go, &j)) {
		bad(name);
		return;
	}
	pthread_join(th, NULL);
	pthread_attr_destroy(&at);
	if (j.rc || j.hash != dia1_hash(n))
		bad(name);
}

/* The same child in both slots, with every node in one segment.
 * The multi-segment builder above stays the gated shape.
 */
static int build_seg1(struct capn *c, int n)
{
	capn_ptr r, child;
	struct capn_segment *seg;
	size_t need;
	int i;

	capn_init_malloc(c);
	need = 64u + (size_t) n * 16u;
	if (need > (size_t) 0x7fffffff)
		return -1;
	seg = c->create(c->user, 0, (int) need);
	if (!seg)
		return -1;
	capn_append_segment(c, seg);
	r = capn_root(c);
	child = capn_new_struct(seg, 0, 1);
	if (!child.data || r.seg != seg)
		return -1;
	for (i = 0; i < n; i++) {
		capn_ptr node = capn_new_struct(seg, 0, 2);

		if (!node.data || node.seg != seg ||
		    capn_setp(node, 0, child) ||
		    capn_setp(node, 1, child))
			return -1;
		child = node;
	}
	return capn_setp(r, 0, child);
}

static uint64_t seg1_hash(int n)
{
	switch (n) {
	case 250: return 0x1ad87cf0c84b0e6full;
	case 251: return 0x1324e757c1b4aa1full;
	case 1000: return 0x6f1c29bb08582c4full;
	case 100000: return 0x54dde91a8784e8cfull;
	case 1000000: return 0xfd83973e6382dacfull;
	default: return 1;
	}
}

static void seg1_row(int n)
{
	struct capn c;
	struct timespec a, b;
	int rc;
	double us;
	char name[32];

	snprintf(name, sizeof name, "seg1-%d", n);
	memset(&c, 0, sizeof c);
	if (build_seg1(&c, n)) {
		bad(name);
		capn_free(&c);
		return;
	}
	if (row_enter(name)) {
		capn_free(&c);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	rc = capn_setp(capn_root(&c), 0, nul());
	clock_gettime(CLOCK_MONOTONIC, &b);
	row_leave();
	us = (double) (b.tv_sec - a.tv_sec) * 1e6 +
		(double) (b.tv_nsec - a.tv_nsec) / 1e3;
	if (rc || image_hash(&c) != seg1_hash(n) ||
	    (!ZERO_ASAN && us > 2000000.0))
		bad(name);
	capn_free(&c);
}

struct seg1_job {
	int n;
	int rc;
	uint64_t hash;
};

static void *seg1_go(void *p)
{
	struct seg1_job *j = p;
	struct capn c;

	memset(&c, 0, sizeof c);
	if (build_seg1(&c, j->n)) {
		j->rc = 2;
		capn_free(&c);
		return NULL;
	}
	j->rc = capn_setp(capn_root(&c), 0, nul());
	j->hash = image_hash(&c);
	capn_free(&c);
	return NULL;
}

static void seg1_64k(int n)
{
	pthread_t th;
	pthread_attr_t at;
	struct seg1_job j;
	char name[40];

	snprintf(name, sizeof name, "seg1-%d-64k", n);
	j.n = n;
	j.rc = 9;
	j.hash = 1;
	if (pthread_attr_init(&at) ||
	    pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, seg1_go, &j)) {
		bad(name);
		return;
	}
	pthread_join(th, NULL);
	pthread_attr_destroy(&at);
	if (j.rc || j.hash != seg1_hash(n))
		bad(name);
}

/* A struct or a three-slot fan whose body sits far below the pointer.
 * The landing is inside the segment. A byte beside the pointer stays.
 */
static void off_row(int off, int fan)
{
	size_t extra = fan ? 4u : 1u;
	size_t words = (size_t) off + 1u + extra;
	size_t bytes = words * 8u;
	struct capn c;
	struct capn_segment s;
	char *b;
	int rc;
	unsigned char data;
	char name[40];

	snprintf(name, sizeof name, "%s-off-%d", fan ? "fan" : "struct", off);
	b = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (b == MAP_FAILED) {
		bad(name);
		return;
	}
	if (!fan) {
		put_word(b, spu(off, 1, 0));
		put_word(b + ((size_t) off + 1u) * 8u, 0xa5a5a5a5a5a5a5a5ull);
	} else {
		put_word(b, spu(off, 0, 3));
		put_word(b + ((size_t) off + 1u) * 8u, sp(2, 1, 0));
		put_word(b + ((size_t) off + 4u) * 8u, 0xa5a5a5a5a5a5a5a5ull);
	}
	b[8] = 0x5a;
	memset(&c, 0, sizeof c);
	attach(&c, &s, b, bytes);
	c.segnum = 1;
	rc = capn_setp(capn_root(&c), 0, nul());
	data = (unsigned char) b[((size_t) off + extra) * 8u];
	if (rc || data || (unsigned char) b[0] || (unsigned char) b[8] != 0x5a)
		bad(name);
	munmap(b, bytes);
}

/* List elements are one data word and a null pointer, with a gap between. */
static void gap_row(int n)
{
	size_t words = (size_t) 1 + (size_t) 4 * (size_t) n;
	struct capn c;
	struct capn_segment s;
	char *b;
	int i, rc;
	size_t holes, k;
	char name[32];

	snprintf(name, sizeof name, "gap-%d", n);
	b = calloc(words, 8);
	if (!b) {
		bad(name);
		return;
	}
	put_word(b, lp(0, 6, n));
	for (i = 0; i < n; i++) {
		int el = 1 + i;
		int st = 1 + n + 3 * i;

		put_word(b + (size_t) el * 8, spu(st - el - 1, 1, 1));
		put_word(b + (size_t) st * 8, 0xa5a5a5a5a5a5a5a5ull);
		put_word(b + (size_t) (st + 2) * 8, 0x5a5a5a5a5a5a5a5aull);
	}
	memset(&c, 0, sizeof c);
	attach(&c, &s, b, words * 8u);
	c.segnum = 1;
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
	if (!under_vg() && (rc || !walk_heap_ok()))
		bad(name);
#else
	if (rc)
		bad(name);
#endif
	holes = 0;
	for (k = 0; k < words * 8u; k++)
		if ((unsigned char) b[k] == 0x5a)
			holes++;
	if (holes != (size_t) n * 8u)
		bad(name);
	free(b);
}

static void u_rows(void)
{
	int offs[2];
	int i;

	dia1_row(250);
	dia1_row(251);
	dia1_row(1000);
	dia1_64k(250);
	dia1_64k(251);
	dia1_64k(1000);
	seg1_row(250);
	seg1_row(251);
	seg1_row(1000);
	seg1_row(100000);
	seg1_row(1000000);
	seg1_64k(250);
	seg1_64k(251);
	seg1_64k(1000);
	seg1_64k(100000);
	seg1_64k(1000000);
	offs[0] = 1 << 20;
	offs[1] = (1 << 20) + 1;
	for (i = 0; i < 2; i++) {
		off_row(offs[i], 0);
		off_row(offs[i], 1);
	}
	gap_row(40);
	gap_row(100);
	gap_row(1000);
	gap_row(20000);
}

/* Long diamonds and far offsets each have their own meson test.
 * AddressSanitizer runs the same rows.
 */
static void dia_part(const char *which)
{
	int big[2];
	int i;

	if (!strcmp(which, "100000")) {
		dia1_row(100000);
		dia1_64k(100000);
		return;
	}
	if (!strcmp(which, "1000000")) {
		dia1_row(1000000);
		return;
	}
	if (!strcmp(which, "1000000-64k")) {
		dia1_64k(1000000);
		return;
	}
	if (!strcmp(which, "off")) {
		big[0] = 1 << 24;
		big[1] = 1 << 28;
		for (i = 0; i < 2; i++) {
			off_row(big[i], 0);
			off_row(big[i], 1);
		}
		return;
	}
	bad("dia-part");
}

static void t_rows(void)
{
	panel_row(120, 1, "side-120");
	panel_row(127, 2, "side-127");
	panel_row(200, 2, "side-200");
	panel_row(1000, 2, "side-1000");
	panel_row(100000, 2, "side-100000");
	panel_64k(127, "side-127-64k");
	panel_64k(200, "side-200-64k");
	panel_64k(1000, "side-1000-64k");
	cross_row();
	span9_row();
	span_leak_row();
	cover_row();
	seal_pad_row();
	set_root_row();
	land_dia_row();
	plant_mid_row();
	seg_hit_row();
	u_rows();
}

/* A has 8 spare bytes and B holds 16. The copy splits across them.
 * With create set, no empty segment is appended.
 */
static void split_copy_row(int create_on)
{
	struct capn c, sc;
	struct capn_segment a, b, *s;
	char ab[32], bb[16];
	capn_ptr root, src, kid;
	int rc, nseg, empty;
	char name[32];

	snprintf(name, sizeof name, create_on ? "split-create" : "split-null");
	memset(ab, 0, sizeof ab);
	memset(bb, 0, sizeof bb);
	qwr(ab, 0xa5a5a5a5a5a5a5a5ull);
	qwr(ab + 8, 0x0000000100000000ull);
	qwr(ab + 16, 0x1111111111111111ull);
	memset(&c, 0, sizeof c);
	if (create_on)
		capn_init_malloc(&c);
	memset(&a, 0, sizeof a);
	memset(&b, 0, sizeof b);
	a.data = ab;
	a.len = 24;
	a.cap = 32;
	b.data = bb;
	b.len = 0;
	b.cap = 16;
	capn_append_segment(&c, &a);
	capn_append_segment(&c, &b);
	c.segnum = 2;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &a;
	root.data = ab;
	root.datasz = 8;
	root.ptrs = 1;
	capn_init_malloc(&sc);
	src = capn_new_struct(capn_root(&sc).seg, 0, 1);
	kid = capn_new_struct(src.seg, 8, 0);
	if (!src.data || !kid.data) {
		bad(name);
		capn_free(&sc);
		if (create_on)
			capn_free(&c);
		return;
	}
	memset(kid.data, 0x22, 8);
	if (capn_setp(src, 0, kid)) {
		bad(name);
		capn_free(&sc);
		if (create_on)
			capn_free(&c);
		return;
	}
	rc = capn_setp(root, 0, src);
	nseg = 0;
	empty = 0;
	for (s = c.seglist; s; s = s->next) {
		nseg++;
		if (s->len == 0)
			empty = 1;
	}
	if (rc || empty || nseg != 2 || a.len != 32 || b.len != 16 ||
	    qrd(ab + 8) != 0x0001000000000004ull ||
	    qrd(ab + 24) != 0x0000000100000002ull ||
	    qrd(bb) != 0x0000000100000000ull ||
	    qrd(bb + 8) != 0x2222222222222222ull)
		bad(name);
	capn_free(&sc);
	if (create_on)
		capn_free(&c);
}

static void *sil_200_go(void *p)
{
	(void) p;
	sil_chain(200, "sil-200-64k");
	return NULL;
}

static void sil_200_64k(void)
{
	pthread_t th;
	pthread_attr_t at;

	if (pthread_attr_init(&at) ||
	    pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, sil_200_go, NULL)) {
		bad("sil-200-64k");
		return;
	}
	pthread_join(th, NULL);
	pthread_attr_destroy(&at);
}

struct near_job {
	char *b;
	size_t n;
	int rc;
};

static void *near_go(void *p)
{
	struct near_job *j = p;
	struct capn c;
	struct capn_segment s;

	memset(&c, 0, sizeof c);
	memset(&s, 0, sizeof s);
	s.data = j->b;
	s.len = j->n;
	s.cap = j->n;
	capn_append_segment(&c, &s);
	c.segnum = 1;
	j->rc = capn_setp(capn_root(&c), 0, nul());
	capn_free(&c);
	return NULL;
}

static void near_fill(char *b, int kind, int n, int gap)
{
	int i;

	if (kind < 3) {
		size_t stride = (size_t) (2 + gap);

		for (i = 0; i < n; i++) {
			size_t p = (size_t) i * stride;
			int g;

			put_word(b + p * 8u, lpu(gap, 7, 2));
			for (g = 0; g < gap; g++)
				memset(b + (p + 1u + (size_t) g) * 8u, 0x5a, 8);
			put_word(b + (p + 1u + (size_t) gap) * 8u, sp(1, 0, 1));
		}
		put_word(b + (size_t) n * stride * 8u, sp(0, 1, 0));
		memset(b + ((size_t) n * stride + 1u) * 8u, 0xa5, 8);
		return;
	}
	{
		size_t stride = 3;
		uint64_t tag = kind == 3 ? sp(1, 0, 2) : sp(2, 0, 1);

		for (i = 0; i < n; i++) {
			size_t p = (size_t) i * stride;

			put_word(b + p * 8u, lp(1, 7, 3));
			put_word(b + (p + 2u) * 8u, tag);
		}
		put_word(b + (size_t) n * stride * 8u, sp(1, 1, 0));
		memset(b + ((size_t) n * stride + 2u) * 8u, 0xa5, 8);
	}
}

static int near_ok(char *b, int kind, int n, int gap)
{
	size_t i;

	if (kind < 3) {
		size_t stride = (size_t) (2 + gap);

		for (i = 0; i < (size_t) n; i++) {
			size_t p = i * stride;
			size_t g;

			if (get_word(b + p * 8u) ||
			    get_word(b + (p + 1u + (size_t) gap) * 8u))
				return 0;
			for (g = 0; g < (size_t) gap; g++) {
				unsigned char *q = (unsigned char *) b +
					(p + 1u + g) * 8u;
				int k;

				for (k = 0; k < 8; k++) {
					if (q[k] != 0x5a)
						return 0;
				}
			}
		}
		if (get_word(b + (size_t) n * stride * 8u) ||
		    ((unsigned char *) b)[((size_t) n * stride + 1u) * 8u])
			return 0;
		return 1;
	}
	for (i = 0; i < ((size_t) n * 3u + 3u) * 8u; i++) {
		if (b[i])
			return 0;
	}
	return 1;
}

/* Each near composite runs on a 64 KiB stack. */
static void near_one(int kind, int n, const char *name)
{
	int gap = kind == 1 ? 1 : kind == 2 ? 2 : 0;
	size_t words = kind < 3 ? (size_t) n * (size_t) (2 + gap) + 2u
				: (size_t) n * 3u + 3u;
	char *b = (char *) calloc(words, 8u);
	pthread_t th;
	pthread_attr_t at;
	struct near_job j;

	if (!b) {
		bad(name);
		return;
	}
	near_fill(b, kind, n, gap);
	j.b = b;
	j.n = words * 8u;
	j.rc = 9;
	if (pthread_attr_init(&at)) {
		bad(name);
		free(b);
		return;
	}
	if (pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, near_go, &j)) {
		bad(name);
		pthread_attr_destroy(&at);
		free(b);
		return;
	}
	pthread_join(th, NULL);
	pthread_attr_destroy(&at);
	if (j.rc || !near_ok(b, kind, n, gap))
		bad(name);
	free(b);
}

static void near_rows(void)
{
	near_one(0, 4000, "near-off0-4000");
	near_one(1, 4000, "near-off1-4000");
	near_one(2, 4000, "near-off2-4000");
	near_one(3, 4000, "near-ps2-4000");
	near_one(4, 4000, "near-el2-4000");
}

static int nest_words(char *b, int off, int depth)
{
	int child, slot, words;

	if (depth <= 0) {
		if (b) {
			put_word(b + (size_t) off * 8u, sp(1, 1, 0));
			memset(b + (size_t) (off + 1) * 8u, 0xa5, 8);
		}
		return 2;
	}
	child = nest_words(b, off + 1, depth - 1);
	words = child + 2;
	slot = off + 1 + child;
	if (b) {
		put_word(b + (size_t) off * 8u, sp(1, child, 1));
		/* The declared count ends on this pointer word.
		 * words includes the word after it.
		 */
		put_word(b + (size_t) slot * 8u, lpu(-child - 1, 7, child + 1));
	}
	return words;
}

/* kind 0 is a side composite in slot 0 and the chain in slot 1.
 * kind 1 reverses those slots.
 * kind 2 points both slots at the one chain.
 * kind 3 puts the chain in element 1.
 * kind 4 is a struct whose second pointer is the chain.
 * Each link's side leaf is a one-word composite.
 * kind 5 and 6 use a four-word side, kind 7 and 8 a three-word side.
 * Odd kinds put that side in slot 0.
 * kind 9 is a struct chain.
 * kind 10 is a struct held by a composite.
 * kind 11 is a composite held by a struct.
 * kind 12 and 13 put a side struct on either side of the chain.
 * kind 14 nests each composite inside its parent.
 * kind 15 to 17 put text, a composite, or a nested struct behind the chain.
 * kind 18 to 20 reverse those slots.
 * kind 21 alternates the side slot.
 * kind 22 keeps the long path in the last slot.
 * kind 23 follows a pointer list to the next struct.
 * kind 24 follows a composite to the next struct.
 * The run uses a 64 KiB stack.
 */
static void put_at(char *b, size_t w, uint64_t v)
{
	put_word(b + w * 8u, v);
}

static void text_at(char *b, size_t w, size_t target)
{
	int off = (int) target - (int) w - 1;

	put_at(b, w, lpu(off, 6, 1));
	put_at(b, target, lp(0, 2, 8));
	memset(b + (target + 1u) * 8u, 0xa5, 8);
}

static void comp_at(char *b, size_t w, size_t target)
{
	int off = (int) target - (int) w - 1;

	put_at(b, w, lpu(off, 7, 2));
	put_at(b, target, sp(1, 1, 0));
	memset(b + (target + 1u) * 8u, 0xa5, 8);
}

static void nest_at(char *b, size_t w, size_t target)
{
	int off = (int) target - (int) w - 1;

	put_at(b, w, spu(off, 0, 1));
	put_at(b, target, sp(0, 0, 1));
	put_at(b, target + 1u, lp(0, 2, 8));
	memset(b + (target + 2u) * 8u, 0xa5, 8);
}

static void list_chain_fill(char *b, int n)
{
	int i;
	size_t pay = (size_t) (10 * n + 4);

	put_at(b, 0, sp(0, 0, 2));
	for (i = 0; i < n; i++) {
		size_t body = i == 0 ? 1u : (size_t) (10 * i);
		size_t elem = i == 0 ? 3u : (size_t) (10 * i + 2);
		size_t text = pay + (size_t) i * 2u;
		int toff = (int) text - (int) body - 1;

		put_at(b, body, lpu(toff, 6, 1));
		put_at(b, text, lp(0, 2, 8));
		memset(b + (text + 1u) * 8u, 0xa5, 8);
		if (i + 1 == n) {
			put_at(b, body + 1u, 0);
		} else {
			int loff = (int) elem - (int) (body + 1u) - 1;
			size_t next = (size_t) (10 * (i + 1));
			int soff = (int) next - (int) elem - 1;

			put_at(b, body + 1u, lpu(loff, 6, 1));
			put_at(b, elem, spu(soff, 0, 2));
		}
	}
}

static void comp_chain_fill(char *b, int n)
{
	int i;
	size_t pay = (size_t) (10 * n + 8);

	put_at(b, 0, sp(0, 0, 2));
	for (i = 0; i < n; i++) {
		size_t body = i == 0 ? 1u : (size_t) (10 * i);
		size_t leaf = pay + (size_t) i * 2u;
		int loff = (int) leaf - (int) body - 1;

		put_at(b, body, lpu(loff, 7, 2));
		put_at(b, leaf, sp(1, 1, 0));
		memset(b + (leaf + 1u) * 8u, 0xa5, 8);
		if (i + 1 == n) {
			put_at(b, body + 1u, 0);
		} else {
			size_t tag = body + 2u;
			size_t elem = body + 3u;
			size_t next = (size_t) (10 * (i + 1));
			int coff = (int) tag - (int) (body + 1u) - 1;
			int soff = (int) next - (int) elem - 1;

			put_at(b, body + 1u, lpu(coff, 7, 2));
			put_at(b, tag, sp(1, 0, 1));
			put_at(b, elem, spu(soff, 0, 2));
		}
	}
}

static void qshape_fill(char *b, int kind, int n)
{
	int i;

	if (kind == 23) {
		list_chain_fill(b, n);
		return;
	}
	if (kind == 24) {
		comp_chain_fill(b, n);
		return;
	}
	if (kind >= 15 && kind <= 20) {
		int later = kind <= 17;
		int stride = (kind == 17 || kind == 20) ? 3 : 2;
		size_t base = (size_t) (2 * n + 2);

		if (later)
			put_at(b, 0, sp(0, 0, 2));
		for (i = 0; i < n; i++) {
			size_t side, next, target;

			target = base + (size_t) stride * (size_t) i;
			if (later) {
				side = (size_t) (2 * i + 1);
				next = (size_t) (2 * i + 2);
				if (i + 1 == n)
					put_at(b, next, sp(0, 1, 0));
				else
					put_at(b, next, sp(0, 0, 2));
			} else {
				size_t tagw = (size_t) (2 * i);

				next = tagw + 2u;
				side = tagw + 3u;
				put_at(b, tagw, sp(1, 0, 2));
				if (i + 1 == n)
					put_at(b, next, 0);
				else
					put_at(b, next, sp(1, 0, 2));
			}
			if (kind == 15 || kind == 18)
				text_at(b, side, target);
			else if (kind == 16 || kind == 19)
				comp_at(b, side, target);
			else
				nest_at(b, side, target);
		}
		if (later)
			memset(b + ((size_t) (2 * n + 1)) * 8u, 0xa5, 8);
		return;
	}
	if (kind == 21) {
		size_t base = (size_t) (4 * n + 2);

		for (i = 0; i < n; i++) {
			size_t P = (size_t) i * 4u;
			int even = (i % 2) == 0;
			size_t chain = P + 4u;
			size_t side = even ? P + 3u : P + 5u;
			size_t target = base + (size_t) i * 2u;

			if (i == 0)
				put_at(b, P, sp(2, 0, 2));
			if (i + 1 == n)
				put_at(b, chain, 0);
			else
				put_at(b, chain, ((i + 1) % 2) == 0 ?
					sp(2, 0, 2) : sp(3, 0, 2));
			text_at(b, side, target);
		}
		return;
	}
	if (kind == 22) {
		size_t base = (size_t) (3 * n + 1);

		put_at(b, 0, sp(0, 0, 3));
		for (i = 0; i < n; i++) {
			size_t P = (size_t) i * 3u;
			size_t target = base + (size_t) i * 4u;

			if (i)
				put_at(b, P, sp(0, 0, 3));
			text_at(b, P + 1u, target);
			comp_at(b, P + 2u, target + 2u);
			if (i + 1 == n)
				put_at(b, P + 3u, 0);
			else
				put_at(b, P + 3u, sp(0, 0, 3));
		}
		return;
	}
	if (kind == 9) {
		for (i = 0; i < n; i++)
			put_word(b + (size_t) i * 16u, sp(1, 0, 1));
		put_word(b + (size_t) n * 16u, sp(0, 1, 0));
		memset(b + ((size_t) n * 16u + 8u), 0xa5, 8);
		return;
	}
	if (kind == 10) {
		put_word(b, lp(0, 7, 2));
		for (i = 0; i < n; i++) {
			size_t p = 1u + (size_t) i * 3u;
			int last = i + 1 == n;

			put_word(b + p * 8u, sp(1, 0, 1));
			put_word(b + (p + 1u) * 8u, sp(0, 0, 1));
			if (last) {
				put_word(b + (p + 2u) * 8u, sp(0, 1, 0));
				memset(b + (p + 3u) * 8u, 0xa5, 8);
			} else {
				put_word(b + (p + 2u) * 8u, lp(0, 7, 2));
			}
		}
		return;
	}
	if (kind == 11) {
		for (i = 0; i < n; i++) {
			size_t p = (size_t) i * 4u;
			int last = i + 1 == n;

			put_word(b + p * 8u, sp(0, 0, 1));
			put_word(b + (p + 1u) * 8u, lp(0, 7, 2));
			put_word(b + (p + 2u) * 8u, sp(1, 0, 1));
			if (last)
				put_word(b + (p + 3u) * 8u, sp(0, 1, 0));
			else
				put_word(b + (p + 3u) * 8u, sp(0, 0, 1));
		}
		memset(b + ((size_t) n * 4u) * 8u, 0xa5, 8);
		return;
	}
	if (kind == 12 || kind == 13) {
		int first = kind == 12;

		put_word(b, lp(0, 7, 3));
		for (i = 0; i < n; i++) {
			size_t p = 1u + (size_t) i * 5u;
			int last = i + 1 == n;
			int chain_off = first ? 2 : 3;
			uint64_t chain = lp(chain_off, 7, last ? 2 : 3);
			uint64_t side = sp(first ? 1 : 0, 1, 0);

			put_word(b + p * 8u, sp(1, 0, 2));
			if (first) {
				put_word(b + (p + 1u) * 8u, side);
				put_word(b + (p + 2u) * 8u, chain);
			} else {
				put_word(b + (p + 1u) * 8u, chain);
				put_word(b + (p + 2u) * 8u, side);
			}
			memset(b + (p + 3u) * 8u, 0xa5, 8);
			put_word(b + (p + 4u) * 8u, 0);
		}
		put_word(b + (1u + (size_t) n * 5u) * 8u, sp(1, 1, 0));
		memset(b + (2u + (size_t) n * 5u) * 8u, 0xa5, 8);
		return;
	}
	if (kind == 14) {
		int words = nest_words(b, 1, n);

		put_word(b, lp(0, 7, words));
		return;
	}
	if (kind == 4) {
		int leaf = 2 + 2 * n + 2;

		put_word(b, sp(0, 0, 2));
		for (i = 0; i < n; i++) {
			put_word(b + (size_t) (2 + 2 * i) * 8u, lp(0, 7, 2));
			put_word(b + (size_t) (2 + 2 * i + 1) * 8u, sp(1, 0, 1));
		}
		put_word(b + (size_t) (2 + 2 * n) * 8u, sp(0, 1, 0));
		memset(b + (size_t) (2 + 2 * n + 1) * 8u, 0xa5, 8);
		put_word(b + 8, lpu(leaf - 2, 7, 2));
		put_word(b + (size_t) leaf * 8u, sp(1, 1, 0));
		memset(b + (size_t) (leaf + 1) * 8u, 0xa5, 8);
		return;
	}
	if (kind == 2) {
		put_word(b, lp(0, 7, 3));
		for (i = 0; i < n; i++) {
			size_t p = 1u + (size_t) i * 3u;
			int last = i + 1 == n;

			put_word(b + p * 8u, sp(1, 0, 2));
			if (!last) {
				put_word(b + (p + 1u) * 8u, lp(1, 7, 3));
				put_word(b + (p + 2u) * 8u, lp(0, 7, 3));
			} else {
				put_word(b + (p + 1u) * 8u, lp(1, 7, 2));
				put_word(b + (p + 2u) * 8u, lp(0, 7, 2));
			}
		}
		put_word(b + (1u + (size_t) n * 3u) * 8u, sp(1, 1, 0));
		memset(b + (2u + (size_t) n * 3u) * 8u, 0xa5, 8);
		return;
	}
	if (kind >= 5 && kind <= 8) {
		int side_n = (kind == 5 || kind == 6) ? 4 : 3;
		int side_first = (kind & 1) == 1;
		int stride = 3 + side_n;
		int chain_off = side_first ? stride - 3 : stride - 2;

		put_word(b, lp(0, 7, 3));
		for (i = 0; i < n; i++) {
			size_t p = 1u + (size_t) i * (size_t) stride;
			int last = i + 1 == n;
			uint64_t chain = last ? lp(chain_off, 7, 2) :
				lpu(chain_off, 7, 3);
			uint64_t side = side_first ? lp(1, 7, (unsigned) side_n) :
				lp(0, 7, (unsigned) side_n);
			int k;

			put_word(b + p * 8u, sp(1, 0, 2));
			if (side_first) {
				put_word(b + (p + 1u) * 8u, side);
				put_word(b + (p + 2u) * 8u, chain);
			} else {
				put_word(b + (p + 1u) * 8u, chain);
				put_word(b + (p + 2u) * 8u, side);
			}
			put_word(b + (p + 3u) * 8u, sp(1, side_n - 1, 0));
			for (k = 1; k < side_n; k++)
				memset(b + (p + 3u + (size_t) k) * 8u, 0xa5, 8);
		}
		put_word(b + (1u + (size_t) n * (size_t) stride) * 8u,
			sp(1, 1, 0));
		memset(b + (2u + (size_t) n * (size_t) stride) * 8u, 0xa5, 8);
		return;
	}
	put_word(b, lp(0, 7, 3));
	for (i = 0; i < n; i++) {
		size_t p = 1u + (size_t) i * 5u;
		int last = i + 1 == n;
		uint64_t tag = kind == 3 ? sp(2, 0, 1) : sp(1, 0, 2);

		put_word(b + p * 8u, tag);
		put_word(b + (p + 3u) * 8u, sp(1, 1, 0));
		memset(b + (p + 4u) * 8u, 0xa5, 8);
		if (kind == 1) {
			put_word(b + (p + 1u) * 8u,
				last ? lp(3, 7, 2) : lp(3, 7, 3));
			put_word(b + (p + 2u) * 8u, lp(0, 7, 2));
		} else {
			put_word(b + (p + 1u) * 8u, lp(1, 7, 2));
			put_word(b + (p + 2u) * 8u,
				last ? lp(2, 7, 2) : lp(2, 7, 3));
		}
	}
	put_word(b + (1u + (size_t) n * 5u) * 8u, sp(1, 1, 0));
	memset(b + (2u + (size_t) n * 5u) * 8u, 0xa5, 8);
}

static size_t qshape_words(int kind, int n)
{
	if (kind == 4)
		return (size_t) (2 + 2 * n + 4);
	if (kind == 9)
		return (size_t) n * 2u + 2u;
	if (kind == 15 || kind == 16 || kind == 18 || kind == 19)
		return (size_t) n * 4u + 2u;
	if (kind == 17 || kind == 20)
		return (size_t) n * 5u + 2u;
	if (kind == 21)
		return (size_t) n * 6u + 2u;
	if (kind == 22)
		return (size_t) n * 7u + 1u;
	if (kind == 23)
		return (size_t) n * 12u + 4u;
	if (kind == 24)
		return (size_t) n * 12u + 8u;
	if (kind == 10)
		return 1u + (size_t) n * 3u + 1u;
	if (kind == 11)
		return (size_t) n * 4u + 1u;
	if (kind == 12 || kind == 13)
		return 1u + (size_t) n * 5u + 2u;
	if (kind == 14)
		return (size_t) nest_words(NULL, 1, n) + 1u;
	if (kind == 2)
		return (size_t) (1 + n * 3 + 2);
	if (kind == 5 || kind == 6)
		return (size_t) (1 + n * 7 + 2);
	if (kind == 7 || kind == 8)
		return (size_t) (1 + n * 6 + 2);
	return (size_t) (1 + n * 5 + 2);
}

static void qshape_one(int kind, int n, const char *name)
{
	size_t words = qshape_words(kind, n);
	char *b = (char *) calloc(words, 8u);
	pthread_t th;
	pthread_attr_t at;
	struct near_job j;
	size_t i;

	if (!b) {
		bad(name);
		return;
	}
	qshape_fill(b, kind, n);
	j.b = b;
	j.n = words * 8u;
	j.rc = 9;
	if (pthread_attr_init(&at)) {
		bad(name);
		free(b);
		return;
	}
	if (pthread_attr_setstacksize(&at, 64 * 1024) ||
	    pthread_create(&th, &at, near_go, &j)) {
		bad(name);
		pthread_attr_destroy(&at);
		free(b);
		return;
	}
	pthread_join(th, NULL);
	pthread_attr_destroy(&at);
	if (j.rc)
		bad(name);
	for (i = 0; i < j.n && !j.rc; i++) {
		if (b[i]) {
			bad(name);
			break;
		}
	}
	free(b);
}

static void wide_clear(const char *name, char *b, size_t n, double limit)
{
	struct capn c;
	struct capn_segment s;
	struct timespec a, z;
	double us;
	size_t i;
	int rc;

	memset(&c, 0, sizeof c);
	attach(&c, &s, b, n);
	c.segnum = 1;
	if (clock_gettime(CLOCK_MONOTONIC, &a)) {
		bad(name);
		capn_free(&c);
		return;
	}
	rc = capn_setp(capn_root(&c), 0, nul());
	if (clock_gettime(CLOCK_MONOTONIC, &z)) {
		bad(name);
		capn_free(&c);
		return;
	}
	us = (double) (z.tv_sec - a.tv_sec) * 1000000.0 +
		(double) (z.tv_nsec - a.tv_nsec) / 1000.0;
	if (rc)
		bad(name);
	for (i = 0; i < n; i++) {
		if (b[i]) {
			bad(name);
			break;
		}
	}
	if (!ZERO_ASAN && us > limit)
		bad(name);
	capn_free(&c);
}

/* List(Text), a wide struct, and a composite list. One clear each. */
static void wide_rows(void)
{
	enum { TN = 100000, FN = 4000, CN = 20000 };
	size_t tw = 1u + (size_t) TN * 2u;
	size_t fw = 1u + (size_t) FN * 2u;
	size_t cw = 2u + (size_t) CN * 2u;
	char *tb = (char *) calloc(tw, 8u);
	char *fb = (char *) calloc(fw, 8u);
	char *cb = (char *) calloc(cw, 8u);
	size_t i;

	if (!tb || !fb || !cb) {
		bad("wide");
		free(tb);
		free(fb);
		free(cb);
		return;
	}
	put_word(tb, lp(0, 6, TN));
	for (i = 0; i < (size_t) TN; i++) {
		put_word(tb + (1u + i) * 8u, lpu(TN - 1, 2, 1));
		memset(tb + (1u + (size_t) TN + i) * 8u, 0xa5, 8);
	}
	put_word(fb, sp(0, 0, FN));
	for (i = 0; i < (size_t) FN; i++) {
		put_word(fb + (1u + i) * 8u, spu(FN - 1, 1, 0));
		memset(fb + (1u + (size_t) FN + i) * 8u, 0xa5, 8);
	}
	put_word(cb, lp(0, 7, CN + 1));
	put_word(cb + 8, spu(CN, 0, 1));
	for (i = 0; i < (size_t) CN; i++) {
		put_word(cb + (2u + i) * 8u, spu(CN - 1, 1, 0));
		memset(cb + (2u + (size_t) CN + i) * 8u, 0xa5, 8);
	}
	wide_clear("list-text-100000", tb, tw * 8u, 1000000.0);
	wide_clear("fan-ptr-4000", fb, fw * 8u, 1000000.0);
	wide_clear("comp-list-20000", cb, cw * 8u, 1000000.0);
	free(tb);
	free(fb);
	free(cb);
}

static void shape_depth(int kind, const char *base)
{
	static const int ns[5] = { 2, 40, 64, 1000, 4000 };
	int i;

	for (i = 0; i < 5; i++) {
		char name[64];

		snprintf(name, sizeof name, "%s-%d", base, ns[i]);
		qshape_one(kind, ns[i], name);
	}
}

static void shape_rows(void)
{
	shape_depth(0, "shape-side0");
	shape_depth(1, "shape-side1");
	shape_depth(2, "shape-both");
	shape_depth(3, "shape-elchain");
	shape_depth(4, "shape-struct2");
	shape_depth(5, "shape-long0");
	shape_depth(6, "shape-long1");
	shape_depth(7, "shape-eq0");
	shape_depth(8, "shape-eq1");
	shape_depth(9, "shape-schain");
	shape_depth(10, "shape-alt");
	shape_depth(11, "shape-salt");
	shape_depth(12, "shape-sstruct0");
	shape_depth(13, "shape-sstruct1");
	shape_depth(14, "shape-inest");
	shape_depth(15, "shape-text0");
	shape_depth(16, "shape-comp0");
	shape_depth(17, "shape-nest0");
	shape_depth(18, "shape-text1");
	shape_depth(19, "shape-comp1");
	shape_depth(20, "shape-nest1");
	shape_depth(21, "shape-alttext");
	shape_depth(22, "shape-last");
	shape_depth(23, "shape-plist");
	shape_depth(24, "shape-clist");
}

static int prep_kind(struct capn *c, struct capn_segment *seg, char **buf,
		unsigned char **mark, int kind, int n)
{
	size_t words = qshape_words(kind, n);
	size_t i;
	char *b = (char *) calloc(words, 8u);

	if (!b)
		return -1;
	qshape_fill(b, kind, n);
	*mark = NULL;
	for (i = 0; i < words * 8u; i++) {
		if ((unsigned char) b[i] == 0xa5) {
			*mark = (unsigned char *) b + i;
			break;
		}
	}
	if (!*mark) {
		free(b);
		return -1;
	}
	memset(c, 0, sizeof *c);
	attach(c, seg, b, words * 8u);
	c->segnum = 1;
	*buf = b;
	return 0;
}

static void fault_kind(const char *name, int kind, int n)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char *mark;
	char *buf, *snap;
	size_t nb;
	int rc, m, i;

	buf = NULL;
	mark = NULL;
	if (prep_kind(&c, &seg, &buf, &mark, kind, n)) {
		bad(name);
		free(buf);
		return;
	}
#if !ZERO_ASAN
	if (!under_vg()) {
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_fail = 0;
		malloc_arm = 1;
	}
#else
	malloc_calls = 0;
	malloc_bytes = 0;
	malloc_fail = 0;
	malloc_arm = 1;
#endif
	rc = capn_setp(capn_root(&c), 0, nul());
	malloc_arm = 0;
#if !ZERO_ASAN
	m = under_vg() ? 0 : malloc_calls;
#else
	m = malloc_calls;
#endif
	if (rc || *mark)
		bad(name);
	capn_free(&c);
	free(buf);
#if !ZERO_ASAN
	if (under_vg())
		return;
#endif
	for (i = 1; i <= m; i++) {
		buf = NULL;
		mark = NULL;
		if (prep_kind(&c, &seg, &buf, &mark, kind, n)) {
			bad(name);
			free(buf);
			return;
		}
		nb = snap_len(&c);
		snap = (char *) malloc(nb ? nb : 1);
		if (!snap || snap_fill(&c, snap, nb)) {
			bad(name);
			free(snap);
			free(buf);
			capn_free(&c);
			return;
		}
		malloc_calls = 0;
		malloc_bytes = 0;
		malloc_limit = i - 1;
		malloc_fail = 1;
		malloc_arm = 1;
		{
			struct segshot shot;

			if (seg_take(&c, &shot)) {
				bad(name);
				malloc_arm = 0;
				free(snap);
				free(buf);
				capn_free(&c);
				return;
			}
			rc = capn_setp(capn_root(&c), 0, nul());
			malloc_arm = 0;
			malloc_fail = 0;
			if (!fault_stop_ok(&c, snap, nb, rc, i, &shot))
				bad(name);
			else if (i > 3 && !snap_same(&c, snap, nb)) {
				char *got = (char *) malloc(nb ? nb : 1);
				int rc2;

				if (!got || snap_fill(&c, got, nb)) {
					bad(name);
				} else {
					capn_free(&c);
					free(buf);
					buf = NULL;
					mark = NULL;
					malloc_arm = 0;
					malloc_fail = 0;
					if (prep_kind(&c, &seg, &buf, &mark, kind, n))
						bad(name);
					else {
						malloc_calls = 0;
						malloc_bytes = 0;
						malloc_limit = i - 1;
						malloc_fail = 1;
						malloc_arm = 1;
						rc2 = capn_setp(capn_root(&c), 0, nul());
						if (rc2 != -1 || !snap_same(&c, got, nb))
							bad(name);
					}
				}
				malloc_arm = 0;
				malloc_fail = 0;
				free(got);
			}
		}
		free(snap);
		capn_free(&c);
		free(buf);
	}
}

static void q_rows(void)
{
	t_rows();
	split_copy_row(0);
	split_copy_row(1);
	sil_200_64k();
	olist_row(16, 49, 0x6d119868d0d675c5ull);
	olist_row(17, 52, 0xe6de58818de62185ull);
	olist_row(33, 100, 0x28fad838e6bf5d85ull);
	olist_row(1000, 3001, 0x3a06e1c426d4dfc5ull);
	mladder_row(17, 65, 0xf64484bc58de4b05ull);
	mladder_row(18, 69, 0x4188eab39b930d85ull);
	mladder_row(24, 93, 0x4215b679fbc9dc85ull);
	mladder_row(40, 157, 0x53bd299075380485ull);
	mladder_row(1000, 3997, 0x65903ba85a896485ull);
	share_cover_row();
	comp_spare_row(0);
	comp_spare_row(1);
	list_out_row();
	far_spare_row(8, -1);
	far_spare_row(16, 0);
	api_ladder(512);
	api_ladder(1024);
	api_ladder(2048);
#if !ZERO_ASAN
	api_ladder(4096);
	api_ladder(8192);
	api_ladder(100000);
#endif
	span_diamond(31, 24);
	span_diamond(31, 64);
	span_diamond(32, 24);
	span_diamond(32, 64);
	span_diamond(64, 24);
	span_diamond(64, 64);
	span_diamond(128, 24);
	span_diamond(128, 64);
	spare_row(8, 8, 0, 0, 40, 0x000000010000000cull);
	spare_row(32, 32, 0, 0, 64, 0x000000040000000cull);
	spare_row(0, 8008, 1, 0, 8040, 0x000100000000000cull);
	spare_row(8, 0, 0, -1, 32, 0);
	ovf_row(8, 268435455);
	ovf_row(8, 268435456);
	ovf_row(8, 268435457);
	ovf_row(2, 1073741824);
	seglen_row(536870911, 0);
	seglen_row(536870912, -1);
	seglen_row(536870914, -1);
	seglen_i64_row();
	comp_huge_row();
	comp_short_row();
	comp_tag_row();
	ptrlist_past_row();
	byte_past_row();
	neg_off_row();
	dfar_empty_row();
	dfar_one_row();
	dfar_past_row("dfar-past-struct", 0x0000000200000012ull, 0, 8, -1, 0);
	dfar_past_row("dfar-past-list", 0x0000000200000012ull,
		0x0000000200000001ull, 8, -1, 0);
	dfar_past_row("dfar-past-pos", 0x0000000200000012ull,
		0x0000000100000000ull, 8, -1, 0);
	dfar_past_row("dfar-past-byte1", 0x0000000200000012ull,
		0x0000000A00000001ull, 8, -1, 0);
	dfar_past_row("dfar-past-comp", 0x0000000200000012ull,
		0x0000000F00000001ull, 8, 2, 0x0000000100000000ull);
	dfar_past_row("dfar-eq-pos", 0x000000020000000Aull,
		0x0000000100000000ull, 8, -1, 0);
	dfar_past_row("dfar-eq-zero", 0x000000020000000Aull, 0, 8, -1, 0);
	dfar_past_row("dfar-eq-byte", 0x000000020000000Aull,
		0x0000000A00000001ull, 8, -1, 0);
	dfar_past_row("dfar-eq-comp", 0x000000020000000Aull,
		0x0000000F00000001ull, 8, 1, 0x0000000100000000ull);
	dfar_past_row("dfar-zlen-0", 0x0000000200000002ull,
		0x0000000100000000ull, 0, -1, 0);
	dfar_past_row("dfar-zlen-1", 0x000000020000000Aull,
		0x0000000100000000ull, 0, -1, 0);
	errno_cell_row();
	s_rows();
}

/* 5000 nested struct pointers, and the last word points at the first body.
 * The walk must refuse that cycle before it stores.
 */
static void cycle5000_row(void)
{
	enum { N = 5000 };
	size_t bytes = ((size_t) N + 1u) * 8u;
	char *b = (char *) calloc((size_t) N + 1u, 8u);
	char *snap = (char *) malloc(bytes);
	char *segs[1];
	int lens[1];
	int i, rc;

	if (!b || !snap) {
		bad("cycle-5000");
		free(b);
		free(snap);
		return;
	}
	for (i = 0; i < N; i++)
		put_word(b + (size_t) i * 8u, sp(0, 0, 1));
	put_word(b + (size_t) N * 8u, spu(-N, 0, 1));
	memcpy(snap, b, bytes);
	segs[0] = b;
	lens[0] = (int) bytes;
	rc = setp_segs(segs, lens, 1);
	if (rc != -1 || memcmp(b, snap, bytes))
		bad("cycle-5000");
	free(snap);
	free(b);
}

/* 100000 pointer-list slots name one shared 8-byte tail.
 * The clear finishes, and every slot and the tail are zero.
 */
static void diamond100k_row(void)
{
	enum { N = 100000 };
	size_t words = (size_t) N + 2u;
	size_t bytes = words * 8u;
	char *b = (char *) calloc(words, 8u);
	char *segs[1];
	int lens[1];
	int i, rc;

	if (!b) {
		bad("dia-tail-100000");
		return;
	}
	put_word(b, lp(0, 6, N));
	for (i = 0; i < N; i++)
		put_word(b + (size_t) (1 + i) * 8u, sp(N - i - 1, 1, 0));
	memset(b + (size_t) (1 + N) * 8u, 0xa5, 8);
	segs[0] = b;
	lens[0] = (int) bytes;
	rc = setp_segs(segs, lens, 1);
	if (rc) {
		bad("dia-tail-100000");
		free(b);
		return;
	}
	for (i = 0; i < (int) words; i++) {
		if (get_word(b + (size_t) i * 8u)) {
			bad("dia-tail-100000");
			free(b);
			return;
		}
	}
	free(b);
}

/* Two slots name one pointer word that has already been popped.
 * The second child points back at that word.
 * A pop that leaves the key in the table returns -1.
 * The image stays as it was.
 */
static void pop_stale_row(void)
{
	struct capn c;
	struct capn_segment seg;
	char b[40];
	int rc, i;

	memset(b, 0xa5, sizeof b);
	put_word(b + 0, sp(0, 0, 2));
	put_word(b + 8, sp(1, 0, 1));
	put_word(b + 16, sp(1, 0, 1));
	put_word(b + 24, 0);
	put_word(b + 32, spu(-4, 0, 1));
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	rc = capn_setp(capn_root(&c), 0, nul());
	if (rc)
		bad("pop-stale");
	else {
		for (i = 0; i < (int) sizeof b; i++) {
			if (b[i]) {
				bad("pop-stale");
				break;
			}
		}
	}
	capn_free(&c);
}

/* The list body starts inside the segment and the byte count runs past it.
 * A second segment claims a length that wraps its data pointer.
 * zfit rejects both. The segment length is not in the pointer word.
 */
static void addr_wrap_row(void)
{
	struct capn c;
	struct capn_segment seg, far;
	char b[64], snap[64];
	/* 0xFFFF below the top of the address space. Adding 0x20000 wraps
	 * that base on a 32-bit pointer and on a 64-bit pointer.
	 */
	char *hi = (char *) (UINTPTR_MAX - (uintptr_t) 0xFFFFu);
	int rc;

	memset(b, 0xa5, sizeof b);
	put_word(b, lp(0, 2, 24));
	memcpy(snap, b, sizeof b);
	capn_init_malloc(&c);
	attach(&c, &seg, b, sizeof b);
	seg.len = 16;
	seg.cap = 16;
	rc = capn_setp(capn_root(&c), 0, nul());
	memset(snap, 0, 8);
	if (rc || memcmp(b, snap, sizeof b))
		bad("addr-wrap");
	capn_free(&c);

	memset(b, 0xa5, sizeof b);
	put_word(b, fp(0, 8, 1));
	put_word(b + 8, fp(1, 0, 0));
	put_word(b + 16, sp(0, 1, 0));
	memcpy(snap, b, 24);
	memset(&far, 0, sizeof far);
	far.data = hi;
	far.len = 0x20000;
	far.cap = far.len;
	capn_init_malloc(&c);
	attach(&c, &seg, b, 24);
	capn_append_segment(&c, &far);
	if (row_enter("addr-wrap")) {
		capn_free(&c);
		return;
	}
	rc = capn_setp(capn_root(&c), 0, nul());
	row_leave();
	if (rc == 0 || memcmp(b, snap, 24))
		bad("addr-wrap");
	capn_free(&c);
}

int main(void) {
	pthread_t th;
	pthread_attr_t at;

	arm_rows();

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
	if (getenv("ZERO_DIA")) {
		dia_part(getenv("ZERO_DIA"));
		if (fails) {
			fprintf(stderr, "%d failed\n", fails);
			return 1;
		}
		printf("zero overwrite ok\n");
		return 0;
	}

	pop_stale_row();
	addr_wrap_row();
	struct_row(); data_row(); ptrlist_row(); composite_row();
	wire("far", far_fill, 32, 0, 0, 0, 24, 24);
	wire("double", dbl_fill, 40, 0, 0, 0, 32, 32);
	wire("padfar", pad_fill, 48, 1, 0, 0, 40, 40);
	cap_row(); cap_image(); self_row(); shared_row(); twice_row();
	wire("null-el", null_fill, 48, 0, 1, 16, 24, 40);
	wire("deep", deep_fill, 70 * 8, 0, 0, 63 * 8, 40, 68 * 8);
	reject_row();
	image_rows();
	prefix_rows();
	big_u64_row();
	bound_rows();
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
	span_rows();
	list_cycle_rows();
	vote_rows();
	q_rows();
	near_rows();
	wide_rows();
	shape_rows();
	cycle5000_row();
	diamond100k_row();
	if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
	printf("zero overwrite ok\n");
	return 0;
}
