/* Test-only allocator interposer. Sanitizer builds do not load it.
 * Linux loads it with LD_PRELOAD and finds the next malloc with dlsym.
 * macOS binds each image's malloc to libSystem by name, so an inserted
 * library only replaces it through a __DATA,__interpose table. dyld
 * leaves the interposing image itself bound to libSystem, so the hooks
 * call malloc directly there.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#if defined(__APPLE__)
#define OOM_HOOK(name) oom_hook_##name
#else
#define OOM_HOOK(name) name
#endif

__attribute__((visibility("default"))) int oom_arm;
__attribute__((visibility("default"))) int oom_fail_at;
__attribute__((visibility("default"))) int oom_count;
__attribute__((visibility("default"))) int oom_tripped;
__attribute__((visibility("default"))) int oom_live;

static void *(*real_malloc)(size_t);
static void *(*real_calloc)(size_t, size_t);
static void *(*real_realloc)(void *, size_t);
static void (*real_free)(void *);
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
#if defined(__APPLE__)
	real_malloc = malloc;
	real_calloc = calloc;
	real_realloc = realloc;
	real_free = free;
#else
	real_malloc = (void *(*)(size_t)) dlsym(RTLD_NEXT, "malloc");
	real_calloc = (void *(*)(size_t, size_t)) dlsym(RTLD_NEXT, "calloc");
	real_realloc = (void *(*)(void *, size_t)) dlsym(RTLD_NEXT, "realloc");
	real_free = (void (*)(void *)) dlsym(RTLD_NEXT, "free");
#endif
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

void *OOM_HOOK(malloc)(size_t n)
{
	if (resolving)
		return scratch_alloc(n);
	if (real_malloc == NULL)
		resolve();
	if (trip())
		return NULL;
	{
		void *p = real_malloc(n);
		if (p != NULL)
			oom_live++;
		return p;
	}
}

void *OOM_HOOK(calloc)(size_t m, size_t n)
{
	if (resolving)
		return scratch_alloc(m * n);
	if (real_calloc == NULL)
		resolve();
	if (trip())
		return NULL;
	{
		void *p = real_calloc(m, n);
		if (p != NULL)
			oom_live++;
		return p;
	}
}

void *OOM_HOOK(realloc)(void *p, size_t n)
{
	if (resolving)
		return scratch_alloc(n);
	if (real_realloc == NULL)
		resolve();
	if (trip())
		return NULL;
	if (p == NULL) {
		void *q = real_realloc(p, n);
		if (q != NULL)
			oom_live++;
		return q;
	}
	return real_realloc(p, n);
}

static int from_scratch(const void *p)
{
	return p >= (const void *) scratch &&
	       p < (const void *) (scratch + sizeof scratch);
}

void OOM_HOOK(free)(void *p)
{
	if (p == NULL || from_scratch(p))
		return;
	if (real_free == NULL) {
		if (resolving)
			return;
		resolve();
	}
	oom_live--;
	real_free(p);
}

#if defined(__APPLE__)
struct oom_interpose {
	const void *hook;
	const void *real;
};

__attribute__((used, section("__DATA,__interpose")))
static const struct oom_interpose oom_interposers[] = {
	{(const void *) OOM_HOOK(malloc), (const void *) malloc},
	{(const void *) OOM_HOOK(calloc), (const void *) calloc},
	{(const void *) OOM_HOOK(realloc), (const void *) realloc},
	{(const void *) OOM_HOOK(free), (const void *) free},
};
#endif
