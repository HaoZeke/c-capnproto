/* Accounts for one generator process from startup to exit.
 * Every malloc-family call, every anonymous map, every mremap, and
 * every brk or sbrk is included, whoever the caller is. Bytes taken
 * by mmap or sbrk inside a hooked allocator call are not added again.
 * Peak is the high water of bytes still live. Net is the bytes still
 * live when the process exits.
 *
 * A page is a private or shared anonymous map of at least 1 MiB made
 * by the generator itself. Freed blocks in those pages are filled
 * with 0xa5. The report counts the pages, how many remain at exit,
 * and how many fill runs were visible before unmap.
 */
#undef _FILE_OFFSET_BITS
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef mmap
#undef mmap
#endif
#ifdef mmap64
#undef mmap64
#endif

#define PAGE_MIN ((size_t) 1 << 20)
#define FILL_RUN 16
#define MAX_MAPS 64
#define MAX_RANGES 32
#define SLOTS (1u << 20)
#define TOMB ((uintptr_t) 1)

struct range {
	uintptr_t lo, hi;
};

struct mapped {
	uintptr_t addr;
	size_t len;
	int live;
	int scanned;
};

struct slot {
	uintptr_t p;
	size_t n;
};

static void *(*real_mmap)(void *, size_t, int, int, int, off_t);
static void *(*real_mmap64)(void *, size_t, int, int, int, off64_t);
static int (*real_munmap)(void *, size_t);
static void *(*real_mremap)(void *, size_t, size_t, int, void *);
static void *(*real_malloc)(size_t);
static void *(*real_calloc)(size_t, size_t);
static void *(*real_realloc)(void *, size_t);
static void (*real_free)(void *);
static int (*real_posix_memalign)(void **, size_t, size_t);
static void *(*real_aligned_alloc)(size_t, size_t);
static void *(*real_memalign)(size_t, size_t);
static void *(*real_valloc)(size_t);
static void *(*real_pvalloc)(size_t);
static void *(*real_sbrk)(intptr_t);
static int (*real_brk)(void *);
static struct range ranges[MAX_RANGES];
static struct mapped maps[MAX_MAPS];
static struct slot slots[SLOTS];
static char boot[1 << 16];
static size_t boot_used;
static int nranges, nmaps, fills, overflow, ready, heap_overflow;
static size_t live_bytes, peak_bytes;
static unsigned long calls;
static __thread int depth;

static int exe_has(uintptr_t x)
{
	int i;

	for (i = 0; i < nranges; i++)
		if (x >= ranges[i].lo && x < ranges[i].hi)
			return 1;
	return 0;
}

static int is_boot(const void *p)
{
	uintptr_t a = (uintptr_t) p;

	return a >= (uintptr_t) boot && a < (uintptr_t) boot + sizeof boot;
}

static void *boot_alloc(size_t n)
{
	size_t a = (boot_used + 15u) & ~(size_t) 15u;

	if (n > sizeof boot || a > sizeof boot - n)
		return NULL;
	boot_used = a + n;
	return boot + a;
}

static int mul_size(size_t a, size_t b, size_t *out)
{
	if (a != 0 && b > SIZE_MAX / a)
		return 0;
	*out = a * b;
	return 1;
}

static void *sys_mmap_off(void *addr, size_t len, int prot, int flags,
                          int fd, off64_t off)
{
	long r;

#if defined(__i386__) || defined(__arm__)
	/* mmap2 takes a page offset. A byte offset that is not a
	 * multiple of the page is rejected. */
	if (((unsigned long long) off & 4095ULL) != 0) {
		errno = EINVAL;
		return MAP_FAILED;
	}
	r = syscall(SYS_mmap2, addr, len, prot, flags, fd,
	            (unsigned long) ((unsigned long long) off >> 12));
#else
	r = syscall(SYS_mmap, addr, len, prot, flags, fd, (long) off);
#endif
	if (r == -1)
		return MAP_FAILED;
	return (void *) r;
}

static void load_exe(void)
{
	char exe[4096], line[2048];
	ssize_t n;
	FILE *f;

	n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n < 0)
		return;
	exe[n] = 0;
	f = fopen("/proc/self/maps", "r");
	if (f == NULL)
		return;
	while (fgets(line, sizeof line, f) != NULL) {
		unsigned long lo, hi;
		char perm[8], *path;

		if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perm) != 3)
			continue;
		path = strchr(line, '/');
		if (path == NULL)
			continue;
		path[strcspn(path, "\n")] = 0;
		if (strcmp(path, exe) != 0)
			continue;
		if (strchr(perm, 'x') == NULL)
			continue;
		if (nranges == MAX_RANGES)
			continue;
		ranges[nranges].lo = (uintptr_t) lo;
		ranges[nranges].hi = (uintptr_t) hi;
		nranges++;
	}
	fclose(f);
}

static void add_live(size_t n)
{
	if (n > SIZE_MAX - live_bytes) {
		heap_overflow = 1;
		live_bytes = SIZE_MAX;
	} else {
		live_bytes += n;
	}
	if (live_bytes > peak_bytes)
		peak_bytes = live_bytes;
}

static void sub_live(size_t n)
{
	if (n > live_bytes) {
		heap_overflow = 1;
		live_bytes = 0;
		return;
	}
	live_bytes -= n;
}

static void slot_put(uintptr_t p, size_t n)
{
	uint32_t h, i, tomb;

	if (p == 0 || p == TOMB)
		return;
	h = (uint32_t) (p >> 4) * 0x9E3779B1u;
	tomb = SLOTS;
	for (i = 0; i < SLOTS; i++) {
		uint32_t k = (h + i) & (SLOTS - 1);

		if (slots[k].p == p) {
			slots[k].n = n;
			return;
		}
		if (slots[k].p == TOMB) {
			if (tomb == SLOTS)
				tomb = k;
			continue;
		}
		if (slots[k].p == 0) {
			if (tomb != SLOTS)
				k = tomb;
			slots[k].p = p;
			slots[k].n = n;
			return;
		}
	}
	if (tomb != SLOTS) {
		slots[tomb].p = p;
		slots[tomb].n = n;
		return;
	}
	heap_overflow = 1;
}

static size_t slot_take(uintptr_t p)
{
	uint32_t h, i;

	if (p == 0 || p == TOMB)
		return 0;
	h = (uint32_t) (p >> 4) * 0x9E3779B1u;
	for (i = 0; i < SLOTS; i++) {
		uint32_t k = (h + i) & (SLOTS - 1);

		if (slots[k].p == 0)
			return 0;
		if (slots[k].p == p) {
			size_t n = slots[k].n;

			slots[k].p = TOMB;
			slots[k].n = 0;
			return n;
		}
	}
	return 0;
}

static int counting(void)
{
	return ready && depth == 0;
}

static void track_alloc(void *p, size_t n)
{
	if (!counting() || p == NULL)
		return;
	slot_put((uintptr_t) p, n);
	add_live(n);
}

static int anon_flags(int flags)
{
	if ((flags & MAP_ANONYMOUS) == 0)
		return 0;
	if ((flags & (MAP_PRIVATE | MAP_SHARED)) == 0)
		return 0;
	return 1;
}

static void note_map(const void *caller, void *p, void *addr, size_t len, int flags, int fd)
{
	if (!exe_has((uintptr_t) caller) || addr != NULL || fd != -1 || len < PAGE_MIN)
		return;
	if (!anon_flags(flags))
		return;
	if (nmaps == MAX_MAPS) {
		overflow = 1;
		return;
	}
	maps[nmaps].addr = (uintptr_t) p;
	maps[nmaps].len = len;
	maps[nmaps].live = 1;
	nmaps++;
}

static void account_anon(void *p, size_t len, int flags)
{
	if (!counting() || p == MAP_FAILED || p == NULL || len == 0)
		return;
	if (!anon_flags(flags))
		return;
	slot_put((uintptr_t) p, len);
	add_live(len);
}

static void count_fill(const unsigned char *p, size_t n)
{
	size_t i, run = 0;

	for (i = 0; i < n; i++) {
		if (p[i] == 0xa5) {
			run++;
			continue;
		}
		if (run >= FILL_RUN)
			fills++;
		run = 0;
	}
	if (run >= FILL_RUN)
		fills++;
}

static void observe(void *addr, size_t len)
{
	uintptr_t a = (uintptr_t) addr;
	int i;

	for (i = 0; i < nmaps; i++) {
		if (!maps[i].live || maps[i].scanned || maps[i].addr != a || maps[i].len != len)
			continue;
		count_fill((const unsigned char *) addr, len);
		maps[i].scanned = 1;
	}
}

static void release_map(void *addr, size_t len)
{
	uintptr_t a = (uintptr_t) addr;
	int i;

	for (i = 0; i < nmaps; i++)
		if (maps[i].addr == a && maps[i].len == len)
			maps[i].live = 0;
}

static void move_map(uintptr_t old, uintptr_t new_addr, size_t new_len)
{
	int i;

	for (i = 0; i < nmaps; i++) {
		if (maps[i].addr != old)
			continue;
		maps[i].addr = new_addr;
		maps[i].len = new_len;
	}
}

static size_t page_size(void)
{
	long p = sysconf(_SC_PAGESIZE);

	if (p < 1)
		return 4096;
	return (size_t) p;
}

static size_t round_page(size_t n)
{
	size_t p = page_size();

	if (n > SIZE_MAX - (p - 1))
		return n;
	return (n + p - 1) & ~(p - 1);
}

void *malloc(size_t n)
{
	void *p;

	if (real_malloc == NULL)
		return boot_alloc(n);
	if (counting())
		calls++;
	depth++;
	p = real_malloc(n);
	depth--;
	track_alloc(p, n);
	return p;
}

void *calloc(size_t nm, size_t sz)
{
	size_t n;
	void *p;

	if (!mul_size(nm, sz, &n)) {
		heap_overflow = 1;
		errno = ENOMEM;
		return NULL;
	}
	if (real_calloc == NULL) {
		p = real_malloc != NULL ? real_malloc(n) : boot_alloc(n);
		if (p != NULL)
			memset(p, 0, n);
		return p;
	}
	if (counting())
		calls++;
	depth++;
	p = real_calloc(nm, sz);
	depth--;
	track_alloc(p, n);
	return p;
}

void *realloc(void *p, size_t n)
{
	void *q;
	size_t old = 0;
	int count;

	if (real_realloc == NULL) {
		q = boot_alloc(n);
		if (q != NULL && p != NULL && is_boot(p))
			memcpy(q, p, n);
		return q;
	}
	count = counting();
	if (count)
		calls++;
	if (count && p != NULL)
		old = slot_take((uintptr_t) p);
	depth++;
	q = real_realloc(p, n);
	depth--;
	if (!count)
		return q;
	if (q == NULL) {
		if (old)
			slot_put((uintptr_t) p, old);
		return NULL;
	}
	if (old)
		sub_live(old);
	if (n > 0)
		track_alloc(q, n);
	return q;
}

void free(void *p)
{
	size_t n = 0;
	int count;

	if (p == NULL || is_boot(p) || real_free == NULL)
		return;
	count = counting();
	if (count)
		n = slot_take((uintptr_t) p);
	depth++;
	real_free(p);
	depth--;
	if (n)
		sub_live(n);
}

int posix_memalign(void **memptr, size_t alignment, size_t size)
{
	int rc;

	if (real_posix_memalign == NULL) {
		errno = ENOMEM;
		return ENOMEM;
	}
	if (counting())
		calls++;
	depth++;
	rc = real_posix_memalign(memptr, alignment, size);
	depth--;
	if (counting() && rc == 0)
		track_alloc(*memptr, size);
	return rc;
}

void *aligned_alloc(size_t alignment, size_t size)
{
	void *p;

	if (real_aligned_alloc == NULL) {
		errno = ENOMEM;
		return NULL;
	}
	if (counting())
		calls++;
	depth++;
	p = real_aligned_alloc(alignment, size);
	depth--;
	track_alloc(p, size);
	return p;
}

void *memalign(size_t alignment, size_t size)
{
	void *p;

	if (real_memalign == NULL) {
		errno = ENOMEM;
		return NULL;
	}
	if (counting())
		calls++;
	depth++;
	p = real_memalign(alignment, size);
	depth--;
	track_alloc(p, size);
	return p;
}

void *valloc(size_t size)
{
	void *p;

	if (real_valloc == NULL) {
		errno = ENOMEM;
		return NULL;
	}
	if (counting())
		calls++;
	depth++;
	p = real_valloc(size);
	depth--;
	track_alloc(p, size);
	return p;
}

void *pvalloc(size_t size)
{
	void *p;
	size_t n;

	if (real_pvalloc == NULL) {
		errno = ENOMEM;
		return NULL;
	}
	n = size == 0 ? page_size() : round_page(size);
	if (counting())
		calls++;
	depth++;
	p = real_pvalloc(size);
	depth--;
	track_alloc(p, n);
	return p;
}

void *sbrk(intptr_t inc)
{
	void *p;

	if (real_sbrk == NULL)
		return (void *) -1;
	depth++;
	p = real_sbrk(inc);
	depth--;
	if (counting() && p != (void *) -1 && inc > 0)
		add_live((size_t) inc);
	else if (counting() && p != (void *) -1 && inc < 0)
		sub_live((size_t) (-inc));
	return p;
}

int brk(void *addr)
{
	void *cur;
	uintptr_t next, prev;
	int rc;

	if (real_sbrk == NULL || real_brk == NULL)
		return -1;
	depth++;
	cur = real_sbrk(0);
	depth--;
	prev = (uintptr_t) cur;
	next = (uintptr_t) addr;
	depth++;
	rc = real_brk(addr);
	depth--;
	if (counting() && rc == 0 && next > prev)
		add_live(next - prev);
	else if (counting() && rc == 0 && next < prev)
		sub_live(prev - next);
	return rc;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	void *p;

	if (!ready || depth || real_mmap == NULL)
		return sys_mmap_off(addr, len, prot, flags, fd, (off64_t) off);
	depth++;
	p = real_mmap(addr, len, prot, flags, fd, off);
	depth--;
	if (p != MAP_FAILED) {
		note_map(__builtin_return_address(0), p, addr, len, flags, fd);
		account_anon(p, len, flags);
	}
	return p;
}

void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off64_t off)
{
	void *p;

	if (!ready || depth || real_mmap64 == NULL)
		return sys_mmap_off(addr, len, prot, flags, fd, off);
	depth++;
	p = real_mmap64(addr, len, prot, flags, fd, off);
	depth--;
	if (p != MAP_FAILED) {
		note_map(__builtin_return_address(0), p, addr, len, flags, fd);
		account_anon(p, len, flags);
	}
	return p;
}

void *mremap(void *old, size_t old_len, size_t new_len, int flags, ...)
{
	void *extra = NULL;
	void *p;
	size_t tracked = 0;
	int count;
	va_list ap;

	if (flags & MREMAP_FIXED) {
		va_start(ap, flags);
		extra = va_arg(ap, void *);
		va_end(ap);
	}
	if (!ready || depth || real_mremap == NULL) {
		long r = syscall(SYS_mremap, old, old_len, new_len, flags, extra);

		if (r == -1)
			return MAP_FAILED;
		return (void *) r;
	}
	count = counting();
	if (count)
		tracked = slot_take((uintptr_t) old);
	depth++;
	p = real_mremap(old, old_len, new_len, flags, extra);
	depth--;
	if (p == MAP_FAILED) {
		if (tracked)
			slot_put((uintptr_t) old, tracked);
		return MAP_FAILED;
	}
	if (tracked) {
		sub_live(tracked);
		slot_put((uintptr_t) p, new_len);
		add_live(new_len);
	}
	move_map((uintptr_t) old, (uintptr_t) p, new_len);
	return p;
}

int munmap(void *addr, size_t len)
{
	int rc;
	size_t tracked = 0;
	int count;

	if (!depth)
		observe(addr, len);
	count = counting();
	if (count)
		tracked = slot_take((uintptr_t) addr);
	if (!ready || depth || real_munmap == NULL)
		rc = (int) syscall(SYS_munmap, addr, len);
	else {
		depth++;
		rc = real_munmap(addr, len);
		depth--;
	}
	if (rc == 0 && !depth)
		release_map(addr, len);
	if (rc == 0 && tracked != 0 && tracked == len)
		sub_live(tracked);
	else if (tracked != 0)
		slot_put((uintptr_t) addr, tracked);
	return rc;
}

__attribute__((constructor)) static void json_arena_init(void)
{
	real_malloc = dlsym(RTLD_NEXT, "malloc");
	real_free = dlsym(RTLD_NEXT, "free");
	real_calloc = dlsym(RTLD_NEXT, "calloc");
	real_realloc = dlsym(RTLD_NEXT, "realloc");
	real_posix_memalign = dlsym(RTLD_NEXT, "posix_memalign");
	real_aligned_alloc = dlsym(RTLD_NEXT, "aligned_alloc");
	real_memalign = dlsym(RTLD_NEXT, "memalign");
	real_valloc = dlsym(RTLD_NEXT, "valloc");
	real_pvalloc = dlsym(RTLD_NEXT, "pvalloc");
	real_sbrk = dlsym(RTLD_NEXT, "sbrk");
	real_brk = dlsym(RTLD_NEXT, "brk");
	real_mmap = dlsym(RTLD_NEXT, "mmap");
	real_mmap64 = dlsym(RTLD_NEXT, "mmap64");
	real_mremap = dlsym(RTLD_NEXT, "mremap");
	real_munmap = dlsym(RTLD_NEXT, "munmap");
	load_exe();
	ready = 1;
}

__attribute__((destructor)) static void json_arena_report(void)
{
	const char *path = getenv("JSON_ARENA_OUT");
	size_t peak, net;
	unsigned long seen;
	int i, live, pages, fill_n, ov, hov;
	FILE *f;

	peak = peak_bytes;
	net = live_bytes;
	seen = calls;
	pages = nmaps;
	fill_n = fills;
	ov = overflow;
	hov = heap_overflow;
	live = 0;
	for (i = 0; i < nmaps; i++)
		live += maps[i].live;
	if (path == NULL || path[0] == 0)
		return;
	f = fopen(path, "w");
	if (f == NULL)
		return;
	fprintf(f,
	        "pages %d live %d fills %d overflow %d "
	        "peak %zu net %zu calls %lu heap_overflow %d\n",
	        pages, live, fill_n, ov, peak, net, seen, hov);
	fclose(f);
}
