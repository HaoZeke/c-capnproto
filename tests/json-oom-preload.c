/* Test-only allocator interposer. Sanitizer builds do not load it. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>

__attribute__((visibility("default"))) int oom_arm;
__attribute__((visibility("default"))) int oom_fail_at;
__attribute__((visibility("default"))) int oom_count;
__attribute__((visibility("default"))) int oom_tripped;

static void *(*real_malloc)(size_t);
static void *(*real_calloc)(size_t, size_t);
static void *(*real_realloc)(void *, size_t);
static int resolving;
static char scratch[8192];
static size_t scratch_at;

static void *scratch_alloc(size_t n)
{
	void *p;
	n = (n + 15u) & ~(size_t)15u;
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
	resolving = 0;
}

static int trip(void)
{
	if (!oom_arm || oom_fail_at <= 0)
		return 0;
	oom_count++;
	if (oom_count != oom_fail_at)
		return 0;
	oom_tripped = 1;
	return 1;
}

__attribute__((visibility("default"))) void oom_set(int n)
{
	oom_count = 0;
	oom_fail_at = n;
	oom_tripped = 0;
	oom_arm = n > 0;
}

void *malloc(size_t n)
{
	if (resolving)
		return scratch_alloc(n);
	if (real_malloc == NULL)
		resolve();
	if (trip())
		return NULL;
	return real_malloc(n);
}

void *calloc(size_t m, size_t n)
{
	if (resolving)
		return scratch_alloc(m * n);
	if (real_calloc == NULL)
		resolve();
	if (trip())
		return NULL;
	return real_calloc(m, n);
}

void *realloc(void *p, size_t n)
{
	if (resolving)
		return scratch_alloc(n);
	if (real_realloc == NULL)
		resolve();
	if (trip())
		return NULL;
	return real_realloc(p, n);
}
