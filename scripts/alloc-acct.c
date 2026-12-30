/* Count bytes allocated and zeroed during capn_setp.
 * scripts/alloc-acct.sh builds this file with --wrap=capn_setp.
 * The last wrapped call of a BENCH_ONLY row is the measured clear.
 * ACCT_HIST=1 prints the memset and malloc sizes of the largest clear.
 */
#define _GNU_SOURCE
#include <capnp_c.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

static int g_alloc_calls;
static int g_calloc_calls;
static size_t g_alloc_bytes;
static size_t g_calloc_bytes;
static int g_memset_calls;
static size_t g_memset_bytes;
static int g_in;
static size_t g_hist_max;

enum { HMAX = 64 };

static size_t msz_n[HMAX];
static int msz_c[HMAX];
static int msz_used;
static size_t asz_n[HMAX];
static int asz_c[HMAX];
static int asz_used;

static void bump(size_t *ns, int *cs, int *used, size_t n)
{
	int i;

	for (i = 0; i < *used; i++) {
		if (ns[i] == n) {
			cs[i]++;
			return;
		}
	}
	if (*used < HMAX) {
		ns[*used] = n;
		cs[*used] = 1;
		(*used)++;
	}
}

void *malloc(size_t n)
{
	static void *(*real_malloc)(size_t);

	if (!real_malloc)
		real_malloc = dlsym(RTLD_NEXT, "malloc");
	g_alloc_calls++;
	g_alloc_bytes += n;
	bump(asz_n, asz_c, &asz_used, n);
	return real_malloc(n);
}

void *calloc(size_t m, size_t n)
{
	static void *(*real_calloc)(size_t, size_t);
	size_t bytes;

	if (!real_calloc)
		real_calloc = dlsym(RTLD_NEXT, "calloc");
	bytes = m * n;
	g_alloc_calls++;
	g_calloc_calls++;
	g_alloc_bytes += bytes;
	g_calloc_bytes += bytes;
	bump(asz_n, asz_c, &asz_used, bytes);
	return real_calloc(m, n);
}

static void note_zero(size_t n)
{
	g_memset_calls++;
	g_memset_bytes += n;
	bump(msz_n, msz_c, &msz_used, n);
}

void *memset(void *p, int c, size_t n)
{
	static void *(*real_memset)(void *, int, size_t);

	if (!real_memset)
		real_memset = dlsym(RTLD_NEXT, "memset");
	if (c == 0)
		note_zero(n);
	return real_memset(p, c, n);
}

void *__memset_chk(void *p, int c, size_t n, size_t destlen)
{
	static void *(*real_chk)(void *, int, size_t, size_t);

	if (!real_chk)
		real_chk = dlsym(RTLD_NEXT, "__memset_chk");
	if (c == 0)
		note_zero(n);
	return real_chk(p, c, n, destlen);
}

int __real_capn_setp(capn_ptr p, int off, capn_ptr tgt);

static void hist_print(size_t mb)
{
	int i;

	if (g_in)
		return;
	g_in = 1;
	fprintf(stderr, "HIST begin memset_bytes %zu\n", mb);
	for (i = 0; i < msz_used; i++)
		fprintf(stderr, "msz %zu %d\n", msz_n[i], msz_c[i]);
	for (i = 0; i < asz_used; i++)
		fprintf(stderr, "asz %zu %d\n", asz_n[i], asz_c[i]);
	fprintf(stderr, "HIST end\n");
	g_in = 0;
}

int __wrap_capn_setp(capn_ptr p, int off, capn_ptr tgt)
{
	int rc;
	struct rusage before, after;
	int hist = getenv("ACCT_HIST") != NULL;

	g_alloc_calls = 0;
	g_calloc_calls = 0;
	g_alloc_bytes = 0;
	g_calloc_bytes = 0;
	g_memset_calls = 0;
	g_memset_bytes = 0;
	msz_used = 0;
	asz_used = 0;
	getrusage(RUSAGE_SELF, &before);
	rc = __real_capn_setp(p, off, tgt);
	getrusage(RUSAGE_SELF, &after);
	fprintf(stderr,
		"acct alloc_calls %d calloc_calls %d alloc_bytes %zu "
		"calloc_bytes %zu memset_calls %d memset_bytes %zu "
		"minflt %ld rc %d\n",
		g_alloc_calls, g_calloc_calls, g_alloc_bytes, g_calloc_bytes,
		g_memset_calls, g_memset_bytes,
		after.ru_minflt - before.ru_minflt, rc);
	if (hist && g_memset_bytes > g_hist_max) {
		g_hist_max = g_memset_bytes;
		hist_print(g_memset_bytes);
	}
	return rc;
}

#include "zero-clear-bench.c"
