/* Requested-byte peak of a spaced group cycle of 64, and of a spaced
 * List(Int32) below.
 * The counter is armed around capn_dyn_to_json.
 * On develop f169f2cf, gcc 13.3.0 and clang 18.1.3 with -O2 -DNDEBUG,
 * this counter records 2944. The path set adds the live-table bound
 * from scripts/json-peak-bound.py --path 64, which is 4032 for the
 * 64 inserts of this walk (both generations at the grow from 64 to
 * 128). GROUP64_SPACED_PEAK is 2944 plus that bound.
 * A 65536-byte block kept across json_pretty_struct adds one block
 * per frame and clears the ceiling. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "capn-dyn.h"
#include "capnp_c.h"

#define GROUP64_SPACED_PEAK 6976

enum { PEAK_SLOTS = 8192, GROUP_N = 64 };

static void *(*real_malloc)(size_t);
static void *(*real_calloc)(size_t, size_t);
static void *(*real_realloc)(void *, size_t);
static void (*real_free)(void *);
static int resolving;
static char scratch[8192];
static size_t scratch_at;
static int armed;
static size_t live, peak;
static int slot_overflow;

struct peak_slot {
	void *p;
	size_t n;
};

static struct peak_slot slots[PEAK_SLOTS];
static int nslots;

static void *scratch_alloc(size_t n)
{
	void *p;

	n = (n + 15u) & ~(size_t) 15u;
	if (n == 0)
		n = 16;
	if (scratch_at + n > sizeof scratch)
		return NULL;
	p = scratch + scratch_at;
	scratch_at += n;
	return p;
}

static void resolve(void)
{
	resolving = 1;
	real_malloc = (void *(*)(size_t)) dlsym(RTLD_NEXT, "malloc");
	real_calloc = (void *(*)(size_t, size_t)) dlsym(RTLD_NEXT, "calloc");
	real_realloc = (void *(*)(void *, size_t)) dlsym(RTLD_NEXT, "realloc");
	real_free = (void (*)(void *)) dlsym(RTLD_NEXT, "free");
	resolving = 0;
}

static void note(void *p, size_t n)
{
	if (!armed || p == NULL)
		return;
	if (nslots >= PEAK_SLOTS) {
		slot_overflow = 1;
		return;
	}
	slots[nslots].p = p;
	slots[nslots].n = n;
	nslots++;
	live += n;
	if (live > peak)
		peak = live;
}

static void drop(void *p)
{
	int i;

	if (!armed || p == NULL)
		return;
	for (i = 0; i < nslots; i++) {
		if (slots[i].p != p)
			continue;
		live -= slots[i].n;
		slots[i] = slots[nslots - 1];
		nslots--;
		return;
	}
}

void *malloc(size_t n)
{
	void *p;

	if (resolving)
		return scratch_alloc(n);
	if (real_malloc == NULL)
		resolve();
	p = real_malloc(n);
	note(p, n);
	return p;
}

void *calloc(size_t m, size_t n)
{
	void *p;
	size_t bytes;

	if (resolving)
		return scratch_alloc(m * n);
	if (real_calloc == NULL)
		resolve();
	p = real_calloc(m, n);
	bytes = m * n;
	if (m != 0 && bytes / m != n)
		bytes = 0;
	note(p, bytes);
	return p;
}

void *realloc(void *p, size_t n)
{
	void *q;

	if (resolving)
		return scratch_alloc(n);
	if (real_realloc == NULL)
		resolve();
	q = real_realloc(p, n);
	if (q == NULL)
		return NULL;
	drop(p);
	note(q, n);
	return q;
}

void free(void *p)
{
	if (resolving)
		return;
	if (real_free == NULL)
		resolve();
	drop(p);
	real_free(p);
}

static void arm(void)
{
	nslots = 0;
	live = 0;
	peak = 0;
	slot_overflow = 0;
	armed = 1;
}

static void zfield(struct capn_dyn_field *f, const char *name, uint8_t kind)
{
	memset(f, 0, sizeof *f);
	f->name = name;
	f->type.kind = kind;
	f->discriminant = CAPN_DYN_NO_DISCRIMINANT;
}

static void zstruct(struct capn_dyn_struct *s, const char *name, uint16_t ptrs,
                    struct capn_dyn_field *fields, int nfields)
{
	memset(s, 0, sizeof *s);
	s->name = name;
	s->pointers = ptrs;
	s->fields = fields;
	s->nfields = nfields;
}

static int group64(void)
{
	struct capn_dyn_field inner, grp;
	struct capn_dyn_struct g, outer;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	size_t got;
	int k;

	zfield(&inner, "p", CAPN_DYN_STRUCT);
	inner.type.st = &outer;
	zstruct(&g, "G", 1, &inner, 1);
	zfield(&grp, "g", CAPN_DYN_STRUCT);
	grp.is_group = 1;
	grp.type.st = &g;
	zstruct(&outer, "Outer", 1, &grp, 1);
	nodes = (capn_ptr *) calloc(GROUP_N, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < GROUP_N; k++)
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
	for (k = 0; k < GROUP_N - 1; k++) {
		if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0)
			return 3;
	}
	if (capn_setp(nodes[GROUP_N - 1], 0, nodes[0]) != 0)
		return 3;
	c.decode_err = 0;
	c.traversal_used = 0;
	arm();
	out = capn_dyn_to_json(&outer, nodes[0], 0);
	armed = 0;
	got = peak;
	/* A peak of 0 means the library's malloc calls bypassed this file. */
	if (out != NULL || c.decode_err != 1 || slot_overflow || got == 0 ||
	    got > (size_t) GROUP64_SPACED_PEAK) {
		fprintf(stderr,
		        "group64 spaced peak %zu doc %zu err %d overflow %d ceiling %d\n",
		        got, out ? strlen(out) : 0, c.decode_err, slot_overflow,
		        GROUP64_SPACED_PEAK);
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

/* A spaced List(Int32) of LIST_N elements of at most 3 digits. Each
 * element keeps a piece and its string buffer, which starts at 16
 * bytes. The joined list doubles from 16 to LIST_JOIN. The ceiling
 * allows a second block of that size. With gcc 13.3 -O2 on LP64 this
 * counter records 40208. A 256-byte start adds 240 bytes per
 * element and exceeds the ceiling. */
enum { LIST_N = 1000, LIST_JOIN = 8192 };

static int list_pieces(void)
{
	static struct capn_dyn_type elem;
	struct capn_dyn_field f;
	struct capn_dyn_struct s;
	struct capn c;
	capn_ptr root;
	capn_list32 l;
	size_t ceiling = (size_t) LIST_N * (16 + sizeof(char *) + sizeof(size_t)) +
	                 2 * (size_t) LIST_JOIN;
	char *out;
	size_t got;
	int i;

	memset(&elem, 0, sizeof elem);
	elem.kind = CAPN_DYN_INT32;
	zfield(&f, "v", CAPN_DYN_LIST);
	f.type.elem = &elem;
	zstruct(&s, "L", 1, &f, 1);
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 0, 1);
	l = capn_new_list32(root.seg, LIST_N);
	if (root.data == NULL || l.p.data == NULL)
		return 3;
	for (i = 0; i < LIST_N; i++)
		capn_set32(l, i, (uint32_t) i);
	if (capn_setp(root, 0, l.p) != 0)
		return 3;
	arm();
	out = capn_dyn_to_json(&s, root, 0);
	armed = 0;
	got = peak;
	if (out == NULL || slot_overflow || got == 0 || got > ceiling) {
		fprintf(stderr, "list pieces peak %zu doc %zu overflow %d ceiling %zu\n",
		        got, out ? strlen(out) : 0, slot_overflow, ceiling);
		free(out);
		capn_free(&c);
		return 1;
	}
	free(out);
	capn_free(&c);
	return 0;
}

int main(void)
{
	int rc = group64();

	return rc ? rc : list_pieces();
}
