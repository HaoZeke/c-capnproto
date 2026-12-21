/* Peak hook for scripts/json-time.c.
 *
 * Link this file with json-time.c. s49_enter and s49_leave arm the
 * counter around capn_dyn_to_json. The snapshot is the live requested
 * bytes at the moment the total is highest.
 *
 *   cc -O2 -std=c99 -Wall -D_FILE_OFFSET_BITS=64 -rdynamic \
 *      -I lib -I compiler -I scripts \
 *      -o json-peak scripts/json-time.c scripts/json-peak-hooks.c -ldl -lcapnp_c
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PEAK_SLOTS = 65536 };

static void *(*real_malloc)(size_t);
static void *(*real_calloc)(size_t, size_t);
static void *(*real_realloc)(void *, size_t);
static void (*real_free)(void *);
static int resolving;
static char scratch[65536];
static size_t scratch_at;
static int armed;
static size_t live, peak;
static int calls;
static int slot_overflow;

struct peak_slot {
	void *p;
	size_t n;
};

static struct peak_slot slots[PEAK_SLOTS];
static int nslots;
static size_t snap[PEAK_SLOTS];
static int snap_n;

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

static void shoot(void)
{
	int i;

	snap_n = nslots;
	for (i = 0; i < nslots; i++)
		snap[i] = slots[i].n;
}

static void note(void *p, size_t n)
{
	if (!armed || p == NULL)
		return;
	calls++;
	if (nslots >= PEAK_SLOTS) {
		slot_overflow = 1;
		return;
	}
	slots[nslots].p = p;
	slots[nslots].n = n;
	nslots++;
	live += n;
	if (live > peak) {
		peak = live;
		shoot();
	}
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

void s49_enter(void)
{
	nslots = 0;
	snap_n = 0;
	live = 0;
	peak = 0;
	calls = 0;
	slot_overflow = 0;
	armed = 1;
}

void s49_leave(void)
{
	int i;

	armed = 0;
	printf("ALLOC %d\n", calls);
	printf("PEAK %zu\n", peak);
	printf("LIVE");
	for (i = 0; i < snap_n; i++)
		printf(" %zu", snap[i]);
	printf("\nOVER %d\n", slot_overflow);
}
