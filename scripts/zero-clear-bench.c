/* Time one capn_setp. scripts/zero-clear-bench.sh builds this file.
 * Pass that script a base tree to print both medians.
 * The median is the 11th sample of 21 clears.
 * Rows: list0-1000, list2-1000, list2p-1000, ord-nest4, wide-31,
 * wide3-8, wide3-31, wide3-32, wide3-40, struct8,
 * twop-34, twop-64, twop-1000, twop-10000, fan3-40, fan3-64,
 * fan4-40, fan4-64, packed and gapped and multi-segment fans,
 * two-pointer fans, and a forked twop-100000.
 * packed-fan is 4000 struct pointers in one segment.
 * packed-text is 100000 texts of one byte.
 * packed-abcd is 100000 texts of the four bytes abcd.
 * packed-plist-20000 is a pointer list of 20000 one-word structs.
 * packed-comp-20000 is a composite list of 20000 one-word structs.
 * bucket-N and stride-N are the adversarial rows at that width.
 */
#define _POSIX_C_SOURCE 200809L
#include "capnp_c.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>
#ifdef GRIND
#include <valgrind/callgrind.h>
#endif

/* PAIR_BENCH links two prefixed copies of the library into this process.
 * scripts/pair-rows.sh builds it. Each sample is tip, then develop, on
 * the one pinned core. The reported ratio is the median of those 21
 * pair ratios, half-up to two decimals. The raw medians are printed too.
 */
#ifdef PAIR_BENCH
struct pair_api {
	void (*init_malloc)(struct capn *);
	void (*free_)(struct capn *);
	capn_ptr (*root)(struct capn *);
	capn_ptr (*new_struct)(struct capn_segment *, int, int);
	capn_ptr (*new_struct_list)(struct capn_segment *, int, int, int);
	capn_ptr (*new_ptr_list)(struct capn_segment *, int);
	capn_ptr (*new_list)(struct capn_segment *, int, int, int);
	capn_ptr (*getp)(capn_ptr, int, int);
	int (*setp)(capn_ptr, int, capn_ptr);
	void (*append_segment)(struct capn *, struct capn_segment *);
};
static struct pair_api *pair_cur;
static struct pair_api tip_api, dev_api;
static int pair_bad;

#define capn_init_malloc(c) pair_cur->init_malloc(c)
#define capn_free(c) pair_cur->free_(c)
#define capn_root(c) pair_cur->root(c)
#define capn_new_struct(s, d, p) pair_cur->new_struct((s), (d), (p))
#define capn_new_struct_list(s, n, d, p) pair_cur->new_struct_list((s), (n), (d), (p))
#define capn_new_ptr_list(s, n) pair_cur->new_ptr_list((s), (n))
#define capn_new_list(s, n, d, p) pair_cur->new_list((s), (n), (d), (p))
#define capn_getp(p, o, r) pair_cur->getp((p), (o), (r))
#define capn_setp(p, o, t) pair_cur->setp((p), (o), (t))
#define capn_append_segment(c, s) pair_cur->append_segment((c), (s))

extern void tip_capn_init_malloc(struct capn *);
extern void tip_capn_free(struct capn *);
extern capn_ptr tip_capn_root(struct capn *);
extern capn_ptr tip_capn_new_struct(struct capn_segment *, int, int);
extern capn_ptr tip_capn_new_struct_list(struct capn_segment *, int, int, int);
extern capn_ptr tip_capn_new_ptr_list(struct capn_segment *, int);
extern capn_ptr tip_capn_new_list(struct capn_segment *, int, int, int);
extern capn_ptr tip_capn_getp(capn_ptr, int, int);
extern int tip_capn_setp(capn_ptr, int, capn_ptr);
extern void tip_capn_append_segment(struct capn *, struct capn_segment *);

extern void dev_capn_init_malloc(struct capn *);
extern void dev_capn_free(struct capn *);
extern capn_ptr dev_capn_root(struct capn *);
extern capn_ptr dev_capn_new_struct(struct capn_segment *, int, int);
extern capn_ptr dev_capn_new_struct_list(struct capn_segment *, int, int, int);
extern capn_ptr dev_capn_new_ptr_list(struct capn_segment *, int);
extern capn_ptr dev_capn_new_list(struct capn_segment *, int, int, int);
extern capn_ptr dev_capn_getp(capn_ptr, int, int);
extern int dev_capn_setp(capn_ptr, int, capn_ptr);
extern void dev_capn_append_segment(struct capn *, struct capn_segment *);

static void pair_fill(void)
{
	tip_api.init_malloc = tip_capn_init_malloc;
	tip_api.free_ = tip_capn_free;
	tip_api.root = tip_capn_root;
	tip_api.new_struct = tip_capn_new_struct;
	tip_api.new_struct_list = tip_capn_new_struct_list;
	tip_api.new_ptr_list = tip_capn_new_ptr_list;
	tip_api.new_list = tip_capn_new_list;
	tip_api.getp = tip_capn_getp;
	tip_api.setp = tip_capn_setp;
	tip_api.append_segment = tip_capn_append_segment;
	dev_api.init_malloc = dev_capn_init_malloc;
	dev_api.free_ = dev_capn_free;
	dev_api.root = dev_capn_root;
	dev_api.new_struct = dev_capn_new_struct;
	dev_api.new_struct_list = dev_capn_new_struct_list;
	dev_api.new_ptr_list = dev_capn_new_ptr_list;
	dev_api.new_list = dev_capn_new_list;
	dev_api.getp = dev_capn_getp;
	dev_api.setp = dev_capn_setp;
	dev_api.append_segment = dev_capn_append_segment;
	pair_cur = &tip_api;
}
#endif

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

static const char *only_row;

static void once(const char *name, void (*build)(struct capn *, capn_ptr *))
{
	long long ns[21];
	int k, rc = 0;

	if (only_row && strcmp(only_row, name) != 0)
		return;

#ifdef PAIR_BENCH
	{
		long long tn[21], dn[21], rq[21];
		int i, trc = 0, drc = 0;
		const char *flag = "";

		for (i = 0; i < 2; i++) {
			struct capn c;
			capn_ptr r;

			memset(&c, 0, sizeof c);
			pair_cur = &tip_api;
			build(&c, &r);
			trc |= capn_setp(r, 0, nul());
			capn_free(&c);
			memset(&c, 0, sizeof c);
			pair_cur = &dev_api;
			build(&c, &r);
			drc |= capn_setp(r, 0, nul());
			capn_free(&c);
		}
		for (i = 0; i < 21; i++) {
			struct capn c;
			capn_ptr r;
			long long a, b;

			memset(&c, 0, sizeof c);
			pair_cur = &tip_api;
			build(&c, &r);
			a = nsec();
			trc |= capn_setp(r, 0, nul());
			b = nsec();
			tn[i] = b - a;
			capn_free(&c);
			memset(&c, 0, sizeof c);
			pair_cur = &dev_api;
			build(&c, &r);
			a = nsec();
			drc |= capn_setp(r, 0, nul());
			b = nsec();
			dn[i] = b - a;
			capn_free(&c);
			if (dn[i] <= 0)
				rq[i] = 0;
			else
				rq[i] = (tn[i] * 100 + dn[i] / 2) / dn[i];
		}
		long long raw[21];
		int p;

		memcpy(raw, rq, sizeof raw);
		qsort(tn, 21, sizeof tn[0], cmp_ll);
		qsort(dn, 21, sizeof dn[0], cmp_ll);
		qsort(rq, 21, sizeof rq[0], cmp_ll);
		if (rq[10] > 300 || trc != 0 || drc != 0) {
			flag = " OVER";
			pair_bad++;
		}
		printf("%s tip_med %lld dev_med %lld ratio %lld.%02lld rc %d/%d%s\n",
			name, tn[10], dn[10], rq[10] / 100, rq[10] % 100,
			trc, drc, flag);
		printf("%s pairs", name);
		for (p = 0; p < 21; p++)
			printf(" %lld.%02lld", raw[p] / 100, raw[p] % 100);
		printf("\n");
		{
			long long lo = raw[0], hi = raw[0];

			for (p = 1; p < 21; p++) {
				if (raw[p] < lo)
					lo = raw[p];
				if (raw[p] > hi)
					hi = raw[p];
			}
			hi -= lo;
			printf("%s spread %lld.%02lld\n",
				name, hi / 100, hi % 100);
		}
		fflush(stdout);
		return;
	}
#endif

#ifdef GRIND
	{
		struct capn c;
		capn_ptr r;
		struct capn_segment *sg;
		size_t nbytes = 0, changed = 0, off, j;
		char *snap;

		memset(&c, 0, sizeof c);
		build(&c, &r);
		for (sg = c.seglist; sg; sg = sg->next)
			nbytes += sg->len;
		snap = malloc(nbytes ? nbytes : 1);
		if (!snap)
			return;
		off = 0;
		for (sg = c.seglist; sg; sg = sg->next) {
			memcpy(snap + off, sg->data, sg->len);
			off += sg->len;
		}
#ifdef GRIND
		CALLGRIND_ZERO_STATS;
		CALLGRIND_START_INSTRUMENTATION;
#endif
		rc = capn_setp(r, 0, nul());
#ifdef GRIND
		CALLGRIND_STOP_INSTRUMENTATION;
		CALLGRIND_DUMP_STATS;
#endif
		off = 0;
		for (sg = c.seglist; sg; sg = sg->next) {
			for (j = 0; j < sg->len; j++)
				changed += ((unsigned char) snap[off + j] !=
					(unsigned char) sg->data[j]);
			off += sg->len;
		}
		printf("%s bytes %zu changed %zu words %zu rc %d\n",
			name, nbytes, changed, changed / 8u, rc);
		fflush(stdout);
		free(snap);
		capn_free(&c);
		return;
	}
#endif

	for (k = 0; k < 2; k++) {
		struct capn c;
		capn_ptr r;

		memset(&c, 0, sizeof c);
		build(&c, &r);
		rc |= capn_setp(r, 0, nul());
		capn_free(&c);
	}
	for (k = 0; k < 21; k++) {
		struct capn c;
		capn_ptr r;
		long long a, b;

		memset(&c, 0, sizeof c);
		build(&c, &r);
		a = nsec();
		rc |= capn_setp(r, 0, nul());
		b = nsec();
		ns[k] = b - a;
		if (k == 0 && getenv("BENCH_NZ")) {
			size_t nz = 0;
			struct capn_segment *s;

			for (s = c.seglist; s; s = s->next) {
				size_t j;

				for (j = 0; j < s->len; j++)
					nz += ((unsigned char) s->data[j] == 0xa5);
			}
			printf("nz %zu\n", nz);
		}
		capn_free(&c);
	}
	qsort(ns, 21, sizeof ns[0], cmp_ll);
	printf("%s med %lld rc %d\n", name, ns[10], rc);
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

/* One segment. The root word is the object the clear walks. */
static char *hold;

static void hold_free(void)
{
	free(hold);
	hold = NULL;
}

static char *hold_buf(size_t bytes)
{
	hold_free();
	hold = calloc(1, bytes);
	return hold;
}

static void packed_fan(struct capn *c, capn_ptr *root)
{
	int n = 4000;
	size_t words = 1u + (size_t) n * 2u;
	char *b;
	int i;

	b = hold_buf(words * 8u);
	if (!b) {
		*root = capn_root(c);
		return;
	}
	put64(b, wsp(0, 0, n));
	for (i = 0; i < n; i++) {
		put64(b + (1u + (size_t) i) * 8u, wsp(n - 1, 1, 0));
		memset(b + (1u + (size_t) n + (size_t) i) * 8u, 0xa5, 8);
	}
	{
		struct capn_segment *seg = calloc(1, sizeof *seg);

		if (!seg) {
			*root = capn_root(c);
			return;
		}
		seg->data = b;
		seg->len = words * 8u;
		seg->cap = seg->len;
		capn_append_segment(c, seg);
		c->segnum = 1;
	}
	*root = capn_root(c);
}

/* nbytes 1 stores the byte a. nbytes 4 stores the bytes abcd. */
static void packed_text(struct capn *c, capn_ptr *root, int n, int nbytes)
{
	size_t words = 2u + (size_t) n * 2u;
	char *b;
	size_t i;

	b = hold_buf(words * 8u);
	if (!b) {
		*root = capn_root(c);
		return;
	}
	put64(b, wsp(0, 0, 1));
	put64(b + 8, (1ull) | ((uint64_t) 6 << 32) | ((uint64_t) n << 35));
	for (i = 0; i < (size_t) n; i++) {
		put64(b + (2u + i) * 8u,
			1ull | ((uint32_t) (n - 1) << 2) | ((uint64_t) 2 << 32) |
			((uint64_t) nbytes << 35));
		if (nbytes == 1)
			b[(2u + (size_t) n + i) * 8u] = 'a';
		else
			memcpy(b + (2u + (size_t) n + i) * 8u, "abcd", 4);
	}
	{
		struct capn_segment *seg = calloc(1, sizeof *seg);

		if (!seg) {
			*root = capn_root(c);
			return;
		}
		seg->data = b;
		seg->len = words * 8u;
		seg->cap = seg->len;
		capn_append_segment(c, seg);
		c->segnum = 1;
	}
	*root = capn_root(c);
}

static void b_packed_text(struct capn *c, capn_ptr *r)
{
	packed_text(c, r, 100000, 1);
}

static void b_packed_abcd(struct capn *c, capn_ptr *r)
{
	packed_text(c, r, 100000, 4);
}

static void b_packed_plist(struct capn *c, capn_ptr *root)
{
	int n = 20000;
	size_t words = 1u + (size_t) n * 2u;
	char *b;
	int i;

	b = hold_buf(words * 8u);
	if (!b) {
		*root = capn_root(c);
		return;
	}
	put64(b, 1ull | ((uint64_t) 6 << 32) | ((uint64_t) n << 35));
	for (i = 0; i < n; i++) {
		put64(b + (1u + (size_t) i) * 8u, wsp(n - 1, 1, 0));
		memset(b + (1u + (size_t) n + (size_t) i) * 8u, 0xa5, 8);
	}
	{
		struct capn_segment *seg = calloc(1, sizeof *seg);

		if (!seg) {
			*root = capn_root(c);
			return;
		}
		seg->data = b;
		seg->len = words * 8u;
		seg->cap = seg->len;
		capn_append_segment(c, seg);
		c->segnum = 1;
	}
	*root = capn_root(c);
}

static void b_packed_comp(struct capn *c, capn_ptr *root)
{
	int n = 20000;
	size_t words = 2u + (size_t) n;
	char *b;
	int i;

	b = hold_buf(words * 8u);
	if (!b) {
		*root = capn_root(c);
		return;
	}
	/* The count is the body words after the tag, as write_ptr stores it. */
	put64(b, 1ull | ((uint64_t) 7 << 32) | ((uint64_t) n << 35));
	put64(b + 8, wsp(n, 1, 0));
	for (i = 0; i < n; i++)
		memset(b + (2u + (size_t) i) * 8u, 0xa5, 8);
	{
		struct capn_segment *seg = calloc(1, sizeof *seg);

		if (!seg) {
			*root = capn_root(c);
			return;
		}
		seg->data = b;
		seg->len = words * 8u;
		seg->cap = seg->len;
		capn_append_segment(c, seg);
		c->segnum = 1;
	}
	*root = capn_root(c);
}

static void b_malloc_fan(struct capn *c, capn_ptr *root)
{
	capn_ptr parent, child;
	int i, n = 4000;

	capn_init_malloc(c);
	*root = capn_root(c);
	parent = capn_new_struct(root->seg, 0, n);
	capn_setp(*root, 0, parent);
	for (i = 0; i < n; i++) {
		child = capn_new_struct(parent.seg, 8, 0);
		if (child.data)
			memset(child.data, 0xa5, 8);
		capn_setp(parent, i, child);
	}
}

static void b_malloc_plist(struct capn *c, capn_ptr *root)
{
	capn_ptr list, child;
	int i, n = 20000;

	capn_init_malloc(c);
	*root = capn_root(c);
	list = capn_new_ptr_list(root->seg, n);
	capn_setp(*root, 0, list);
	for (i = 0; i < n; i++) {
		child = capn_new_struct(list.seg, 8, 0);
		if (child.data)
			memset(child.data, 0xa5, 8);
		capn_setp(list, i, child);
	}
}

static void b_malloc_text(struct capn *c, capn_ptr *root)
{
	capn_ptr parent, list, item;
	int i, n = 100000;

	capn_init_malloc(c);
	*root = capn_root(c);
	parent = capn_new_struct(root->seg, 0, 1);
	list = capn_new_ptr_list(parent.seg, n);
	capn_setp(*root, 0, parent);
	capn_setp(parent, 0, list);
	for (i = 0; i < n; i++) {
		item = capn_new_list(list.seg, 1, 1, 0);
		if (item.data)
			item.data[0] = 'a';
		capn_setp(list, i, item);
	}
}

static void b_malloc_comp(struct capn *c, capn_ptr *root)
{
	capn_ptr list;
	int n = 20000;

	capn_init_malloc(c);
	*root = capn_root(c);
	list = capn_new_struct_list(root->seg, n, 8, 0);
	capn_setp(*root, 0, list);
	if (list.data)
		memset(list.data, 0xa5, (size_t) n * 8u);
}

static int bucket_k, stride_k;

static void b_bucket(struct capn *c, capn_ptr *root)
{
	int k = bucket_k;
	size_t gap = (size_t) k - 1u;
	size_t plast = gap * (size_t) k;
	size_t words = plast + 2u;
	size_t bytes = words * 8u;
	size_t mapn = (bytes + 4095u) & ~4095u;
	struct capn_segment *seg;
	char *data;
	int i;

	seg = mmap((void *) 0x5000000000ull, 4096,
		PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED,
		-1, 0);
	data = mmap((void *) 0x6000000000ull, mapn,
		PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED,
		-1, 0);
	if (seg == MAP_FAILED || data == MAP_FAILED) {
		*root = capn_root(c);
		return;
	}
	memset(seg, 0, sizeof *seg);
	memset(data, 0, bytes);
	put64(data, wsp(0, (int) gap - 1, 1));
	for (i = 0; i < k - 1; i++) {
		size_t p = gap * (size_t) (i + 1);

		put64(data + p * 8u, wsp(0, (int) gap - 1, 1));
	}
	put64(data + plast * 8u, wsp(0, 1, 0));
	seg->data = data;
	seg->len = bytes;
	seg->cap = bytes;
	capn_append_segment(c, seg);
	c->segnum = 1;
	*root = capn_root(c);
}

static void b_stride(struct capn *c, capn_ptr *root)
{
	int k = stride_k;
	size_t S = (size_t) k;
	size_t words = S * S + 8u;
	char *b;
	int i;

	b = hold_buf(words * 8u);
	if (!b) {
		*root = capn_root(c);
		return;
	}
	for (i = 0; i < k; i++) {
		size_t slot = ((size_t) i + 1u) * S;

		put64(b + (size_t) i * S * 8u, wsp((int) S - 1, 0, 2));
		put64(b + (slot + 1u) * 8u, wsp(0, 0, 1));
		put64(b + (slot + 2u) * 8u, wsp(0, 0, 1));
	}
	put64(b + S * S * 8u, wsp(4, 0, 1));
	put64(b + (S * S + 5u) * 8u, wsp(0, 0, 1));
	{
		struct capn_segment *seg = calloc(1, sizeof *seg);

		if (!seg) {
			*root = capn_root(c);
			return;
		}
		seg->data = b;
		seg->len = words * 8u;
		seg->cap = seg->len;
		capn_append_segment(c, seg);
		c->segnum = 1;
	}
	*root = capn_root(c);
}

static void b_bucket_16(struct capn *c, capn_ptr *r)
{
	bucket_k = 16;
	b_bucket(c, r);
}

static void b_bucket_256(struct capn *c, capn_ptr *r)
{
	bucket_k = 256;
	b_bucket(c, r);
}

static void b_bucket_1024(struct capn *c, capn_ptr *r)
{
	bucket_k = 1024;
	b_bucket(c, r);
}

static void b_bucket_4096(struct capn *c, capn_ptr *r)
{
	bucket_k = 4096;
	b_bucket(c, r);
}

static void b_stride_16(struct capn *c, capn_ptr *r)
{
	stride_k = 16;
	b_stride(c, r);
}

static void b_stride_256(struct capn *c, capn_ptr *r)
{
	stride_k = 256;
	b_stride(c, r);
}

static void b_stride_1024(struct capn *c, capn_ptr *r)
{
	stride_k = 1024;
	b_stride(c, r);
}

static void b_stride_4096(struct capn *c, capn_ptr *r)
{
	stride_k = 4096;
	b_stride(c, r);
}

#ifdef PAIR_BENCH
/* Develop still faults this chain. Measure tip alone in the parent,
 * and the interleaved pairs in a child, so the fault stays disclosed
 * and does not take the other rows with it.
 */
static void tip_only(const char *name, void (*build)(struct capn *, capn_ptr *))
{
	long long ns[21];
	int i, rc = 0;

	for (i = 0; i < 2; i++) {
		struct capn c;
		capn_ptr r;

		memset(&c, 0, sizeof c);
		pair_cur = &tip_api;
		build(&c, &r);
		rc |= capn_setp(r, 0, nul());
		capn_free(&c);
	}
	for (i = 0; i < 21; i++) {
		struct capn c;
		capn_ptr r;
		long long a, b;

		memset(&c, 0, sizeof c);
		pair_cur = &tip_api;
		build(&c, &r);
		a = nsec();
		rc |= capn_setp(r, 0, nul());
		b = nsec();
		ns[i] = b - a;
		capn_free(&c);
	}
	qsort(ns, 21, sizeof ns[0], cmp_ll);
	printf("%s tip_only med %lld rc %d\n", name, ns[10], rc);
	fflush(stdout);
}
#endif

int main(void)
{
	only_row = getenv("BENCH_ONLY");
#ifdef PAIR_BENCH
	pair_fill();
#endif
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
	once("packed-fan", packed_fan);
	once("packed-text", b_packed_text);
	once("packed-abcd", b_packed_abcd);
	once("packed-plist-20000", b_packed_plist);
	once("packed-comp-20000", b_packed_comp);
	once("malloc-fan", b_malloc_fan);
	once("malloc-plist", b_malloc_plist);
	once("malloc-text", b_malloc_text);
	once("malloc-comp", b_malloc_comp);
	once("bucket-16", b_bucket_16);
	once("bucket-256", b_bucket_256);
	once("bucket-1024", b_bucket_1024);
	once("bucket-4096", b_bucket_4096);
	once("stride-16", b_stride_16);
	once("stride-256", b_stride_256);
	once("stride-1024", b_stride_1024);
	once("stride-4096", b_stride_4096);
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
#ifdef PAIR_BENCH
			printf("twop-100000 disclosed child_status %d\n", st);
#else
			printf("twop-100000 child status %d\n", st);
#endif
			fflush(stdout);
		}
#ifdef PAIR_BENCH
		if (!only_row || strcmp(only_row, "twop-100000") == 0) {
			tw_n = 100000;
			tip_only("twop-100000", b_twop);
		}
#endif
	}
#ifdef PAIR_BENCH
	return pair_bad ? 1 : 0;
#else
	return 0;
#endif
}
