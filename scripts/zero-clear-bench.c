/* Time one capn_setp. scripts/zero-clear-bench.sh builds this file.
 * Pass that script a base tree to print both medians.
 * Rows: list0-1000, list2-1000, list2p-1000, ord-nest4, wide-31,
 * wide3-8, wide3-31, wide3-32, wide3-40, struct8,
 * twop-34, twop-64, twop-1000, twop-10000, fan3-40, fan3-64,
 * fan4-40, fan4-64, packed and gapped and multi-segment fans,
 * two-pointer fans, and a forked twop-100000.
 */
#define _POSIX_C_SOURCE 200809L
#include "capnp_c.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

static capn_ptr nul(void)
{
	capn_ptr z;

	memset(&z, 0, sizeof z);
	return z;
}

static long long nsec(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long) t.tv_sec * 1000000000ll + t.tv_nsec;
}

static int cmp_ll(const void *a, const void *b)
{
	long long x = *(const long long *) a;
	long long y = *(const long long *) b;

	return (x > y) - (x < y);
}

static void chain(struct capn *c, capn_ptr *root, int depth, int dw)
{
	capn_ptr r, s;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	s = capn_new_struct(r.seg, dw * 8, 1);
	capn_setp(r, 0, s);
	for (i = 1; i < depth; i++) {
		capn_ptr nxt = capn_new_struct(r.seg, dw * 8, 1);

		if (s.data && dw)
			memset(s.data, 0xa5, (size_t) dw * 8u);
		capn_setp(s, 0, nxt);
		s = nxt;
	}
	if (s.data && dw)
		memset(s.data, 0xa5, (size_t) dw * 8u);
	{
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (leaf.data)
			memset(leaf.data, 0xa5, 8);
		capn_setp(s, 0, leaf);
	}
	*root = r;
}

static void wide3(struct capn *c, capn_ptr *root, int n)
{
	capn_ptr r, s;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	s = capn_new_struct(r.seg, 0, n);
	for (i = 0; i < n; i++) {
		capn_ptr mid = capn_new_struct(r.seg, 0, 1);
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (leaf.data)
			memset(leaf.data, 0xa5, 8);
		capn_setp(mid, 0, leaf);
		capn_setp(s, i, mid);
	}
	capn_setp(r, 0, s);
	*root = r;
}

static void wide(struct capn *c, capn_ptr *root, int n)
{
	capn_ptr r, s;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	s = capn_new_struct(r.seg, 0, n);
	for (i = 0; i < n; i++) {
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (leaf.data)
			memset(leaf.data, 0xa5, 8);
		capn_setp(s, i, leaf);
	}
	capn_setp(r, 0, s);
	*root = r;
}

static void zlist(struct capn *c, capn_ptr *root, int bytes)
{
	capn_ptr r, L;

	capn_init_malloc(c);
	r = capn_root(c);
	L = capn_new_struct_list(r.seg, 1000, bytes, 0);
	if (L.data && bytes)
		memset(L.data, 0xa5, (size_t) 1000 * (size_t) bytes);
	capn_setp(r, 0, L);
	*root = r;
}

static void clist(struct capn *c, capn_ptr *root, int dw)
{
	capn_ptr r, L;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	L = capn_new_struct_list(r.seg, 1000, dw * 8, 1);
	for (i = 0; i < 1000; i++) {
		capn_ptr el = capn_getp(L, i, 0);
		capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

		if (el.data && dw)
			memset(el.data, 0xa5, (size_t) dw * 8u);
		if (leaf.data)
			memset(leaf.data, 0xa5, 8);
		capn_setp(el, 0, leaf);
	}
	capn_setp(r, 0, L);
	*root = r;
}

static void list2p(struct capn *c, capn_ptr *root)
{
	capn_ptr r, L;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	L = capn_new_struct_list(r.seg, 1000, 8, 2);
	for (i = 0; i < 1000; i++) {
		capn_ptr el = capn_getp(L, i, 0);
		capn_ptr a = capn_new_struct(r.seg, 8, 0);
		capn_ptr b = capn_new_struct(r.seg, 8, 0);

		if (a.data)
			memset(a.data, 0xa5, 8);
		if (b.data)
			memset(b.data, 0xa5, 8);
		capn_setp(el, 0, a);
		capn_setp(el, 1, b);
	}
	capn_setp(r, 0, L);
	*root = r;
}

static void plist2(struct capn *c, capn_ptr *root)
{
	capn_ptr r, top, inner, leaf;
	int i;

	capn_init_malloc(c);
	r = capn_root(c);
	top = capn_new_ptr_list(r.seg, 2);
	inner = capn_new_ptr_list(r.seg, 2);
	capn_setp(r, 0, top);
	capn_setp(top, 0, inner);
	for (i = 0; i < 2; i++) {
		leaf = capn_new_struct(r.seg, 8, 0);
		if (leaf.data)
			memset(leaf.data, 0xa5, 8);
		capn_setp(inner, i, leaf);
	}
	leaf = capn_new_struct(r.seg, 8, 0);
	if (leaf.data)
		memset(leaf.data, 0xa5, 8);
	capn_setp(top, 1, leaf);
	*root = r;
}

static void once(const char *name, void (*build)(struct capn *, capn_ptr *))
{
	long long ns[9];
	int k, rc = 0;

	for (k = 0; k < 2; k++) {
		struct capn c;
		capn_ptr r;

		memset(&c, 0, sizeof c);
		build(&c, &r);
		rc |= capn_setp(r, 0, nul());
		capn_free(&c);
	}
	for (k = 0; k < 9; k++) {
		struct capn c;
		capn_ptr r;
		long long a, b;

		memset(&c, 0, sizeof c);
		build(&c, &r);
		a = nsec();
		rc |= capn_setp(r, 0, nul());
		b = nsec();
		ns[k] = b - a;
		capn_free(&c);
	}
	qsort(ns, 9, sizeof ns[0], cmp_ll);
	printf("%s med %lld rc %d\n", name, ns[4], rc);
	fflush(stdout);
}

static void b_list0z(struct capn *c, capn_ptr *r) { zlist(c, r, 0); }
static void b_list2z(struct capn *c, capn_ptr *r) { zlist(c, r, 16); }
static void b_list0(struct capn *c, capn_ptr *r) { clist(c, r, 0); }
static void b_list2(struct capn *c, capn_ptr *r) { clist(c, r, 2); }
static void b_nest4(struct capn *c, capn_ptr *r) { chain(c, r, 4, 1); }
static void b_wide(struct capn *c, capn_ptr *r) { wide(c, r, 31); }
static void b_wide3_8(struct capn *c, capn_ptr *r) { wide3(c, r, 8); }
static void b_wide3_31(struct capn *c, capn_ptr *r) { wide3(c, r, 31); }
static void b_wide3_32(struct capn *c, capn_ptr *r) { wide3(c, r, 32); }
static void b_wide3_40(struct capn *c, capn_ptr *r) { wide3(c, r, 40); }
static void b_struct8(struct capn *c, capn_ptr *r) { chain(c, r, 1000, 8); }

static int fan_n, fan_mids, fan_gap, fan_fill;

static void b_fan(struct capn *c, capn_ptr *root)
{
	capn_ptr r, s;
	int i, k;

	capn_init_malloc(c);
	r = capn_root(c);
	if (fan_fill) {
		capn_ptr big = capn_new_struct(r.seg, 3500, 0);

		if (big.data)
			memset(big.data, 0x11, 3500);
	}
	s = capn_new_struct(r.seg, 0, fan_n);
	if (fan_gap) {
		capn_ptr gap = capn_new_struct(r.seg, 8, 0);

		if (gap.data)
			memset(gap.data, 0x5a, 8);
	}
	for (i = 0; i < fan_n; i++) {
		capn_ptr cur = s;
		int slot = i;

		for (k = 0; k < fan_mids; k++) {
			capn_ptr mid = capn_new_struct(r.seg, 0, 1);

			capn_setp(cur, slot, mid);
			cur = mid;
			slot = 0;
		}
		{
			capn_ptr leaf = capn_new_struct(r.seg, 8, 0);

			if (leaf.data)
				memset(leaf.data, 0xa5, 8);
			capn_setp(cur, 0, leaf);
		}
	}
	capn_setp(r, 0, s);
	*root = r;
}

static void fan_set(int n, int mids, int gap, int fill)
{
	fan_n = n;
	fan_mids = mids;
	fan_gap = gap;
	fan_fill = fill;
}

static void b_fan3_40(struct capn *c, capn_ptr *r)
{
	fan_set(40, 2, 0, 0);
	b_fan(c, r);
}

static void b_fan3_64(struct capn *c, capn_ptr *r)
{
	fan_set(64, 2, 0, 0);
	b_fan(c, r);
}

static void b_fan4_40(struct capn *c, capn_ptr *r)
{
	fan_set(40, 3, 0, 0);
	b_fan(c, r);
}

static void b_fan4_64(struct capn *c, capn_ptr *r)
{
	fan_set(64, 3, 0, 0);
	b_fan(c, r);
}

static void b_fan_go(struct capn *c, capn_ptr *r, int n, int mids, int gap,
		int fill)
{
	fan_set(n, mids, gap, fill);
	b_fan(c, r);
}

static void b_fan3_100(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 100, 2, 0, 0); }
static void b_fan4_100(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 100, 3, 0, 0); }
static void b_fan5_40(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 40, 4, 0, 0); }
static void b_fan5_64(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 64, 4, 0, 0); }
static void b_fan5_100(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 100, 4, 0, 0); }
static void b_fang3_40(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 40, 2, 1, 0); }
static void b_fang4_40(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 40, 3, 1, 0); }
static void b_fang5_40(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 40, 4, 1, 0); }
static void b_fanm5_100(struct capn *c, capn_ptr *r) { b_fan_go(c, r, 100, 4, 0, 1); }

static int twfan_n, twfan_len;

static void b_twfan(struct capn *c, capn_ptr *root)
{
	capn_ptr r, s;
	int i, k;

	capn_init_malloc(c);
	r = capn_root(c);
	s = capn_new_struct(r.seg, 0, twfan_n);
	for (i = 0; i < twfan_n; i++) {
		capn_ptr cur = s;
		int slot = i;

		for (k = 0; k < twfan_len; k++) {
			capn_ptr mid = capn_new_struct(cur.seg ? cur.seg : r.seg,
					0, 2);

			capn_setp(cur, slot, mid);
			cur = mid;
			slot = 0;
		}
	}
	capn_setp(r, 0, s);
	*root = r;
}

static void b_twfan_40(struct capn *c, capn_ptr *r)
{
	twfan_n = 40;
	twfan_len = 4;
	b_twfan(c, r);
}

static void b_twfan_64(struct capn *c, capn_ptr *r)
{
	twfan_n = 64;
	twfan_len = 8;
	b_twfan(c, r);
}

static void b_twfan_100(struct capn *c, capn_ptr *r)
{
	twfan_n = 100;
	twfan_len = 16;
	b_twfan(c, r);
}

static uint64_t wsp(int off, int dw, int ptrs)
{
	return (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) dw << 32) | ((uint64_t) ptrs << 48);
}

static void put64(char *p, uint64_t v)
{
	uint64_t x = capn_flip64(v);

	memcpy(p, &x, 8);
}

/* Zero-data two-pointer chain.
 * Pointer 0 names the next object.
 * Pointer 1 is zero, or its word sits in that object.
 */
struct twblk {
	struct capn_segment seg;
	char data[];
};

static int tw_n = 1000;

static void b_twop(struct capn *c, capn_ptr *root)
{
	int n = tw_n;
	int words = 3 * (n - 1) + 2;
	struct twblk *blk;
	int i;

	capn_init_malloc(c);
	blk = malloc(sizeof(*blk) + (size_t) words * 8u);
	if (!blk) {
		*root = capn_root(c);
		return;
	}
	memset(blk, 0, sizeof(*blk) + (size_t) words * 8u);
	for (i = 0; i < n - 1; i++) {
		put64(blk->data + (size_t) (3 * i) * 8u, wsp(0, 0, 2));
		put64(blk->data + (size_t) (3 * i + 1) * 8u, wsp(1, 0, 2));
	}
	put64(blk->data + (size_t) (3 * (n - 1)) * 8u, wsp(0, 1, 0));
	put64(blk->data + (size_t) (3 * (n - 1) + 1) * 8u,
		0xa5a5a5a5a5a5a5a5ull);
	blk->seg.data = blk->data;
	blk->seg.len = (size_t) words * 8u;
	blk->seg.cap = blk->seg.len;
	blk->seg.user = blk;
	capn_append_segment(c, &blk->seg);
	*root = capn_root(c);
}

int main(void)
{
	once("list0z-1000", b_list0z);
	once("list2z-1000", b_list2z);
	once("list0-1000", b_list0);
	once("list2-1000", b_list2);
	once("list2p-1000", list2p);
	once("ord-nest4", b_nest4);
	once("wide-31", b_wide);
	once("wide3-8", b_wide3_8);
	once("wide3-31", b_wide3_31);
	once("wide3-32", b_wide3_32);
	once("wide3-40", b_wide3_40);
	once("struct8", b_struct8);
	tw_n = 34;
	once("twop-34", b_twop);
	tw_n = 64;
	once("twop-64", b_twop);
	tw_n = 1000;
	once("twop-1000", b_twop);
	tw_n = 10000;
	once("twop-10000", b_twop);
	once("fan3-40", b_fan3_40);
	once("fan3-64", b_fan3_64);
	once("fan3-100", b_fan3_100);
	once("fan4-40", b_fan4_40);
	once("fan4-64", b_fan4_64);
	once("fan4-100", b_fan4_100);
	once("fan5-40", b_fan5_40);
	once("fan5-64", b_fan5_64);
	once("fan5-100", b_fan5_100);
	once("fang3-40", b_fang3_40);
	once("fang4-40", b_fang4_40);
	once("fang5-40", b_fang5_40);
	once("fanm5-100", b_fanm5_100);
	once("twfan-40-4", b_twfan_40);
	once("twfan-64-8", b_twfan_64);
	once("twfan-100-16", b_twfan_100);
	once("plist-n2", plist2);
	{
		pid_t pid = fork();
		int st = 0;

		if (pid == 0) {
			tw_n = 100000;
			once("twop-100000", b_twop);
			fflush(stdout);
			_exit(0);
		}
		if (pid > 0 && waitpid(pid, &st, 0) == pid &&
		    !(WIFEXITED(st) && WEXITSTATUS(st) == 0)) {
			printf("twop-100000 child status %d\n", st);
			fflush(stdout);
		}
	}
	return 0;
}
