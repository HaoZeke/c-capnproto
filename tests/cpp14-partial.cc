/* What Cap'n Proto C++ 1.4.0 leaves when AnyPointer::clear throws.
 * Meson test cpp14-partial runs tests/cpp14-partial-check.sh.
 * That script compiles this file when pkg-config reports capnp 1.4.0
 * and compares stdout with tests/cpp14-partial.out.
 * Another capnp version exits 77. A missing pkg-config exits 77.
 * Each row prints the return, then every word that changed.
 * A word that stays is not printed. Rows that fit in the buffer also
 * print the canary word just past the object. The overrun, far overrun,
 * capability, and excess rows sit on a guard page. The composite, list,
 * and negative-offset rows do too. The segment-length rows use a builder
 * whose reported word count is not the allocation. The empty double-far
 * row builds its segments with SegmentInit. A one-word tag on a null
 * landing is a separate row. Rows past a one-word segment, and rows
 * whose offset equals that length, print each landing word that
 * changes. Two rows use a length of 0 whose pointer is not null.
 */
#include <capnp/any.h>
#include <capnp/message.h>
#include <kj/exception.h>

#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static sigjmp_buf jmpb;
static volatile sig_atomic_t got_sig;
static volatile uintptr_t fault_at;

static void on_sig(int sig, siginfo_t *info, void *)
{
	got_sig = sig;
	fault_at = info && info->si_addr ? (uintptr_t)info->si_addr : 0;
	siglongjmp(jmpb, 1);
}

static void install_sigs(void)
{
	stack_t ss;
	struct sigaction sa;

	ss.ss_sp = std::malloc(SIGSTKSZ * 8);
	ss.ss_size = SIGSTKSZ * 8;
	ss.ss_flags = 0;
	sigaltstack(&ss, 0);
	std::memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_sig;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_ONSTACK | SA_NODEFER | SA_SIGINFO;
	sigaction(SIGSEGV, &sa, 0);
	sigaction(SIGBUS, &sa, 0);
	sigaction(SIGABRT, &sa, 0);
}

static uint64_t sp(int off, int dw, int ptrs)
{
	return (uint64_t)((uint32_t)off << 2) | ((uint64_t)dw << 32) |
		((uint64_t)ptrs << 48);
}

static uint64_t lp(int off, int es, int count)
{
	return 1ull | (uint64_t)((uint32_t)off << 2) | ((uint64_t)es << 32) |
		((uint64_t)count << 35);
}

static uint64_t fp(int id, int off, int dbl)
{
	return (dbl ? 6ull : 2ull) | (uint64_t)off | ((uint64_t)id << 32);
}

static uint64_t load64(const void *p)
{
	uint64_t v;

	std::memcpy(&v, p, 8);
	return v;
}

static void store64(void *p, uint64_t v)
{
	std::memcpy(p, &v, 8);
}

static void one(const char *name, uint64_t *in, int n)
{
	alignas(8) capnp::word buf[32];
	const uint64_t a5 = 0xa5a5a5a5a5a5a5a5ull;
	pid_t pid = fork();
	int st = 0;
	int i;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	install_sigs();
	std::memset(buf, 0, sizeof buf);
	capnp::MallocMessageBuilder builder(kj::arrayPtr(buf, 32));
	auto root = builder.getRoot<capnp::AnyPointer>();

	for (i = 0; i < n; i++)
		store64(buf + i, in[i]);
	for (i = n; i < 16; i++)
		store64(buf + i, a5);
	std::printf("%s\n", name);
	got_sig = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		try {
			root.clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
	}
	for (i = 0; i < n; i++) {
		uint64_t v = load64(buf + i);

		if (v != in[i])
			std::printf("  w%d %016llx -> %016llx\n", i,
				(unsigned long long)in[i],
				(unsigned long long)v);
	}
	std::printf("  canary %016llx\n",
		(unsigned long long)load64(buf + n));
	std::fflush(stdout);
	_exit(0);
}

/* The segment ends at a guard page. seglen is the whole segment.
 * Words before n are the shape. The rest of the segment is 0xAB.
 * which 0 clears the root. which 1 clears the pointer inside it.
 * The builder stays alive until the image is printed.
 */
static void guarded(const char *name, const uint64_t *in, int n,
		int seglen, int which,
		uint64_t pad = 0xababababababababull)
{
	long page = sysconf(_SC_PAGESIZE);
	size_t bytes = (size_t)seglen * 8u;
	pid_t pid = fork();
	int st = 0;
	int i;

	if ((size_t)page < bytes) {
		std::printf("%s page too small\n", name);
		return;
	}
	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	install_sigs();
	void *map = mmap(0, (size_t)page * 2, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (map == MAP_FAILED)
		_exit(2);
	if (mprotect((char *)map + page, (size_t)page, PROT_NONE))
		_exit(3);
	auto *base = reinterpret_cast<capnp::word *>(
			(char *)map + page - bytes);

	std::memset(base, 0, bytes);
	std::printf("%s\n", name);
	got_sig = 0;
	fault_at = 0;
	{
		capnp::MallocMessageBuilder builder(
				kj::arrayPtr(base, (size_t)seglen));

		for (i = 0; i < seglen; i++)
			store64(base + i, i < n ? in[i] : pad);
		auto root = builder.getRoot<capnp::AnyPointer>();

		if (sigsetjmp(jmpb, 1) == 0) {
			try {
				if (which == 0)
					root.clear();
				else
					root.getAs<capnp::AnyPointer>().clear();
				std::printf("  returned\n");
			} catch (const kj::Exception &ex) {
				std::printf("  threw: %s\n",
					ex.getDescription().cStr());
			} catch (...) {
				std::printf("  threw unknown\n");
			}
		} else {
			void *end = base + seglen;

			std::printf("  signal %d\n", (int)got_sig);
			if ((void *)fault_at == end)
				std::printf("  fault at end\n");
			else
				std::printf("  fault %p end %p\n",
					(void *)fault_at, end);
		}
		for (i = 0; i < seglen; i++) {
			uint64_t v = load64(base + i);
			uint64_t was = i < n ? in[i] : pad;

			if (v != was)
				std::printf("  w%d %016llx -> %016llx\n", i,
					(unsigned long long)was,
					(unsigned long long)v);
		}
		std::fflush(stdout);
		_exit(0);
	}
}

/* The segment starts at the page after a guard page, so a target
 * before the segment faults. The following page is also a guard.
 */
static void before(const char *name, const uint64_t *in, int n, int seglen)
{
	long page = sysconf(_SC_PAGESIZE);
	size_t bytes = (size_t)seglen * 8u;
	pid_t pid = fork();
	int st = 0;
	int i;

	if ((size_t)page < bytes) {
		std::printf("%s page too small\n", name);
		return;
	}
	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	install_sigs();
	void *map = mmap(0, (size_t)page * 3, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (map == MAP_FAILED)
		_exit(2);
	if (mprotect(map, (size_t)page, PROT_NONE))
		_exit(3);
	if (mprotect((char *)map + 2 * page, (size_t)page, PROT_NONE))
		_exit(3);
	auto *base = reinterpret_cast<capnp::word *>((char *)map + page);

	std::memset(base, 0, bytes);
	std::printf("%s\n", name);
	got_sig = 0;
	fault_at = 0;
	{
		auto *builder = new capnp::MallocMessageBuilder(
				kj::arrayPtr(base, (size_t)seglen));

		for (i = 0; i < n && i < seglen; i++)
			store64(base + i, in[i]);
		if (sigsetjmp(jmpb, 1) == 0) {
			try {
				builder->getRoot<capnp::AnyPointer>().clear();
				std::printf("  returned\n");
			} catch (const kj::Exception &ex) {
				std::printf("  threw: %s\n",
					ex.getDescription().cStr());
			} catch (...) {
				std::printf("  threw unknown\n");
			}
		} else {
			std::printf("  signal %d\n", (int)got_sig);
			if (fault_at < (uintptr_t)base)
				std::printf("  fault before start\n");
			else if (fault_at == (uintptr_t)(base + seglen))
				std::printf("  fault at end\n");
			else
				std::printf("  fault inside\n");
		}
		for (i = 0; i < seglen; i++) {
			uint64_t v = load64(base + i);
			uint64_t was = i < n ? in[i] : 0;

			if (v != was)
				std::printf("  w%d %016llx -> %016llx\n", i,
					(unsigned long long)was,
					(unsigned long long)v);
		}
		std::fflush(stdout);
		_exit(0);
	}
}

class InitBuilder : public capnp::MessageBuilder {
public:
	explicit InitBuilder(kj::ArrayPtr<SegmentInit> segs)
		: MessageBuilder(segs) {}

	kj::ArrayPtr<capnp::word> allocateSegment(unsigned) override
	{
		return nullptr;
	}
};

/* Double-far into a segment whose space has length 0.
 * The builder is SegmentInit. tag is the second pad word.
 */
static void dfar_init(const char *name, uint64_t tag)
{
	alignas(8) capnp::word seg0[4];
	alignas(8) capnp::word seg1[4];
	capnp::MessageBuilder::SegmentInit inits[3];
	pid_t pid = fork();
	int st = 0;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	install_sigs();
	std::memset(seg0, 0x11, sizeof seg0);
	std::memset(seg1, 0x22, sizeof seg1);
	store64(seg0, 0x0000000100000006ull);
	store64(seg1, 0x0000000200000002ull);
	store64(seg1 + 1, tag);
	inits[0].space = kj::arrayPtr(seg0, 4);
	inits[0].wordsUsed = 1;
	inits[1].space = kj::arrayPtr(seg1, 4);
	inits[1].wordsUsed = 2;
	inits[2].space = kj::arrayPtr(static_cast<capnp::word *>(nullptr), 0);
	inits[2].wordsUsed = 0;
	std::printf("%s\n", name);
	got_sig = 0;
	fault_at = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		auto *builder = new InitBuilder(kj::arrayPtr(inits, 3));

		try {
			builder->getRoot<capnp::AnyPointer>().clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
		if (fault_at == 0)
			std::printf("  fault at null\n");
	}
	if (load64(seg0) != 0x0000000100000006ull)
		std::printf("  seg0 w0 %016llx -> %016llx\n",
			0x0000000100000006ull,
			(unsigned long long)load64(seg0));
	if (load64(seg1) != 0x0000000200000002ull)
		std::printf("  seg1 w0 %016llx -> %016llx\n",
			0x0000000200000002ull,
			(unsigned long long)load64(seg1));
	if (load64(seg1 + 1) != tag)
		std::printf("  seg1 w1 %016llx -> %016llx\n",
			(unsigned long long)tag,
			(unsigned long long)load64(seg1 + 1));
	std::printf("  tail0 %02x tail1 %02x\n",
		((unsigned char *)(seg0 + 1))[0],
		((unsigned char *)(seg1 + 2))[0]);
	std::fflush(stdout);
	_exit(0);
}

/* Double-far landing. far is the first pad word and tag is the
 * second. seg2 has eight words. space_n and used are the segment
 * the builder sees. plant_at names a word to replace before the
 * clear, or -1 to leave the hex 33 fill. Every changed word prints.
 */
static void dfar_past(const char *name, uint64_t far, uint64_t tag,
		int space_n, int used, int plant_at, uint64_t plant)
{
	alignas(8) capnp::word seg0[4];
	alignas(8) capnp::word seg1[4];
	alignas(8) capnp::word seg2[8];
	uint64_t saved[8];
	capnp::MessageBuilder::SegmentInit inits[3];
	pid_t pid = fork();
	int st = 0;
	int i;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	install_sigs();
	std::memset(seg0, 0x11, sizeof seg0);
	std::memset(seg1, 0x22, sizeof seg1);
	std::memset(seg2, 0x33, sizeof seg2);
	store64(seg0, 0x0000000100000006ull);
	store64(seg1, far);
	store64(seg1 + 1, tag);
	if (plant_at >= 0)
		store64(seg2 + plant_at, plant);
	for (i = 0; i < 8; i++)
		saved[i] = load64(seg2 + i);
	inits[0].space = kj::arrayPtr(seg0, 4);
	inits[0].wordsUsed = 1;
	inits[1].space = kj::arrayPtr(seg1, 4);
	inits[1].wordsUsed = 2;
	inits[2].space = kj::arrayPtr(seg2, (size_t)space_n);
	inits[2].wordsUsed = (size_t)used;
	std::printf("%s\n", name);
	got_sig = 0;
	fault_at = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		auto *builder = new InitBuilder(kj::arrayPtr(inits, 3));

		try {
			builder->getRoot<capnp::AnyPointer>().clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
		if (fault_at == 0)
			std::printf("  fault at null\n");
	}
	if (load64(seg0) != 0x0000000100000006ull)
		std::printf("  seg0 w0 %016llx -> %016llx\n",
			0x0000000100000006ull,
			(unsigned long long)load64(seg0));
	if (load64(seg1) != far)
		std::printf("  seg1 w0 %016llx -> %016llx\n",
			(unsigned long long)far,
			(unsigned long long)load64(seg1));
	if (load64(seg1 + 1) != tag)
		std::printf("  seg1 w1 %016llx -> %016llx\n",
			(unsigned long long)tag,
			(unsigned long long)load64(seg1 + 1));
	for (i = 0; i < 8; i++) {
		if (load64(seg2 + i) != saved[i])
			std::printf("  seg2 w%d %016llx -> %016llx\n", i,
				(unsigned long long)saved[i],
				(unsigned long long)load64(seg2 + i));
	}
	std::printf("  tail0 %02x tail1 %02x tail2 %02x\n",
		((unsigned char *)(seg0 + 1))[0],
		((unsigned char *)(seg1 + 2))[0],
		((unsigned char *)(seg2 + 1))[0]);
	std::fflush(stdout);
	_exit(0);
}

/* Reports a word count that is not the size of the buffer. */
class LieBuilder : public capnp::MessageBuilder {
public:
	LieBuilder(capnp::word *b, size_t n) : buf(b), nwords(n) {}

	kj::ArrayPtr<capnp::word> allocateSegment(unsigned) override
	{
		return kj::arrayPtr(buf, nwords);
	}

private:
	capnp::word *buf;
	size_t nwords;
};

static void lied(const char *name, const uint64_t *in, int n, size_t lie)
{
	long page = sysconf(_SC_PAGESIZE);
	pid_t pid = fork();
	int st = 0;
	int i;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	install_sigs();
	void *map = mmap(0, (size_t)page * 2, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (map == MAP_FAILED)
		_exit(2);
	if (mprotect((char *)map + page, (size_t)page, PROT_NONE))
		_exit(3);
	auto *base = reinterpret_cast<capnp::word *>(map);

	std::memset(base, 0, 64);
	for (i = 0; i < n; i++)
		store64(base + i, in[i]);
	std::printf("%s\n", name);
	got_sig = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		auto *builder = new LieBuilder(base, lie);

		try {
			builder->getRoot<capnp::AnyPointer>().clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
	}
	for (i = 0; i < n; i++) {
		uint64_t v = load64(base + i);

		if (v != in[i])
			std::printf("  w%d %016llx -> %016llx\n", i,
				(unsigned long long)in[i],
				(unsigned long long)v);
	}
	std::fflush(stdout);
	_exit(0);
}

static void shortseg(const char *name, uint64_t *in, int n);
static void sfar_oob(uint64_t *in);
static void wide(const char *name, uint64_t *in, int n, int seglen, int fill);

int main(void)
{
	const uint64_t a5 = 0xa5a5a5a5a5a5a5a5ull;
	const uint64_t b6 = 0xb6b6b6b6b6b6b6b6ull;
	const uint64_t c7 = 0xc7c7c7c7c7c7c7c7ull;
	const uint64_t d8 = 0xd8d8d8d8d8d8d8d8ull;
	const uint64_t one1 = 0x1111111111111111ull;
	const uint64_t two2 = 0x2222222222222222ull;
	const uint64_t tag = 0x0000000100000000ull;
	uint64_t w[16];

	std::memset(w, 0, sizeof w);
	/* Three pointer slots. The first leaf's data is zeroed. The
	 * capability throws when the table is empty. The gap stays.
	 */
	w[0] = sp(0, 0, 3);
	w[1] = sp(2, 1, 0);
	w[2] = 3;
	w[3] = sp(2, 1, 0);
	w[4] = one1;
	w[5] = 0xaaaaaaaaaaaaaaaaull;
	w[6] = two2;
	one("mid3", w, 7);

	std::memset(w, 0, sizeof w);
	w[0] = sp(0, 0, 2);
	w[1] = sp(6, 1, 0);
	w[2] = fp(0, 8, 1);
	w[3] = 0x20;
	w[4] = tag;
	w[5] = 0x11;
	w[6] = b6;
	w[7] = c7;
	w[8] = a5;
	shortseg("nest-kind0", w, 9);
	w[0] = lp(0, 6, 2);
	shortseg("list-kind0", w, 9);

	std::memset(w, 0, sizeof w);
	w[0] = sp(0, 0, 2);
	w[1] = sp(1, 1, 0);
	w[2] = 0x43;
	w[3] = a5;
	w[4] = b6;
	w[5] = c7;
	w[6] = d8;
	shortseg("part43", w, 7);

	std::memset(w, 0xa5, sizeof w);
	w[0] = 0x0000001700000001ull;
	w[1] = 0x0001000000000008ull;
	w[2] = 0x0000000100000004ull;
	w[3] = 0x0000000f00000005ull;
	w[4] = a5;
	w[5] = 0x0000000240000000ull;
	one("rev7", w, 6);

	std::memset(w, 0xa5, sizeof w);
	w[0] = sp(0, 1, 2);
	w[1] = one1;
	w[2] = sp(1, 1, 0);
	w[3] = fp(5, 0, 0);
	w[4] = two2;
	w[5] = a5;
	one("missseg", w, 6);

	std::memset(w, 0, sizeof w);
	w[0] = 3;
	one("cap0", w, 1);
	w[0] = 0x100000003ull;
	one("capidx", w, 1);
	w[0] = sp(0, 0, 2);
	w[1] = sp(1, 1, 0);
	w[2] = 3;
	w[3] = a5;
	one("cap-struct", w, 4);
	w[0] = lp(0, 6, 2);
	one("cap-list", w, 4);
	w[0] = fp(0, 8, 0);
	w[1] = 3;
	one("cap-far", w, 2);
	w[0] = sp(0, 0, 1);
	w[1] = 3;
	one("cap-slot", w, 2);
	w[0] = lp(0, 6, 1);
	w[1] = 3;
	one("cap-list1", w, 2);
	w[0] = sp(0, 0, 2);
	w[1] = sp(2, 1, 0);
	w[2] = lp(2, 7, 1);
	w[3] = 0x11;
	w[4] = a5;
	w[5] = b6;
	one("comp-struct", w, 6);

	std::memset(w, 0xab, sizeof w);
	w[0] = 100ull << 32;
	guarded("overrun", w, 1, 8, 0);

	std::memset(w, 0xab, sizeof w);
	w[0] = 0x000000000000000aull;
	w[1] = 100ull << 32;
	guarded("far-overrun", w, 2, 4, 0);

	w[0] = 0x0001000000000000ull;
	w[1] = 0x0001000000000000ull;
	w[2] = 0x0000000400000003ull;
	guarded("cap-nested", w, 3, 3, 1);

	w[0] = 0x0000000400000003ull;
	guarded("cap-word4", w, 1, 1, 0);

	w[0] = 0x0000000f00000009ull;
	w[1] = 0xb6b6b6b6b6b6b6b6ull;
	w[2] = 0x00000001fffffff8ull;
	w[3] = 0x0000000100000008ull;
	w[4] = 0xc3c3c3c3c3c3c3c3ull;
	w[5] = 0;
	guarded("excess-09", w, 6, 16, 0);

	w[0] = 0x0000000f0000000dull;
	w[1] = 0xb6b6b6b6b6b6b6b6ull;
	w[2] = 0x00000001fffffff8ull;
	w[3] = 0;
	w[4] = 0x0000000100000008ull;
	w[5] = 0xc3c3c3c3c3c3c3c3ull;
	w[6] = 0;
	guarded("excess-0d", w, 7, 16, 0);

	std::memset(w, 0, sizeof w);
	w[0] = 0x1700000001ull;
	w[1] = 0x8000000000040000ull;
	guarded("comp-huge", w, 2, 4, 0, 0);

	std::memset(w, 0, sizeof w);
	w[0] = lp(0, 7, 2);
	w[1] = lp(0, 2, 1);
	one("comp-tag-list", w, 2);

	std::memset(w, 0, sizeof w);
	w[0] = lp(0, 7, 1);
	w[1] = sp(2, 0, 1);
	guarded("comp-short", w, 2, 2, 0);

	std::memset(w, 0, sizeof w);
	w[0] = lp(0, 6, 10);
	guarded("ptrlist-past", w, 1, 2, 0, 0);

	std::memset(w, 0, sizeof w);
	w[0] = lp(0, 2, 100);
	guarded("byte-past", w, 1, 2, 0);

	std::memset(w, 0, sizeof w);
	w[0] = sp(-2, 0, 1);
	before("neg-off", w, 1, 2);

	std::memset(w, 0, sizeof w);
	w[0] = sp(0, 0, 1);
	w[1] = sp(0, 0, 1);
	w[2] = sp(0, 0, 1);
	lied("seglen-over", w, 3, 536870912u);
	lied("seglen-under", w, 3, 536870911u);
	lied("seglen-i64", w, 3, (size_t)1 << 60);
	dfar_init("dfar-empty", 0);
	dfar_init("dfar-one", 0x0000000100000000ull);
	dfar_past("dfar-past-struct", 0x0000000200000012ull, 0, 1, 1, -1, 0);
	dfar_past("dfar-past-list", 0x0000000200000012ull,
		0x0000000200000001ull, 1, 1, -1, 0);
	dfar_past("dfar-past-pos", 0x0000000200000012ull,
		0x0000000100000000ull, 1, 1, -1, 0);
	dfar_past("dfar-past-byte1", 0x0000000200000012ull,
		0x0000000A00000001ull, 1, 1, -1, 0);
	dfar_past("dfar-past-comp", 0x0000000200000012ull,
		0x0000000F00000001ull, 1, 1, 2, 0x0000000100000000ull);
	dfar_past("dfar-eq-pos", 0x000000020000000Aull,
		0x0000000100000000ull, 1, 1, -1, 0);
	dfar_past("dfar-eq-zero", 0x000000020000000Aull, 0, 1, 1, -1, 0);
	dfar_past("dfar-eq-byte", 0x000000020000000Aull,
		0x0000000A00000001ull, 1, 1, -1, 0);
	dfar_past("dfar-eq-comp", 0x000000020000000Aull,
		0x0000000F00000001ull, 1, 1, 1, 0x0000000100000000ull);
	dfar_past("dfar-zlen-0", 0x0000000200000002ull,
		0x0000000100000000ull, 8, 0, -1, 0);
	dfar_past("dfar-zlen-1", 0x000000020000000Aull,
		0x0000000100000000ull, 8, 0, -1, 0);

	std::memset(w, 0, sizeof w);
	w[0] = fp(0, 32, 1);
	w[1] = one1;
	w[2] = two2;
	w[3] = 0x3333333333333333ull;
	w[4] = 0;
	w[5] = sp(0, 4, 0);
	w[6] = 0x6666666666666666ull;
	shortseg("nullfar", w, 7);
	std::memset(w, 0, sizeof w);
	w[0] = fp(0, 8, 1);
	w[1] = 0x20;
	w[2] = tag;
	w[3] = 0x11;
	w[4] = a5;
	w[5] = b6;
	shortseg("kind0", w, 6);
	w[1] = 0x21;
	shortseg("kind1", w, 6);
	w[1] = 0x23;
	shortseg("kind3", w, 6);
	w[1] = 0x43;
	shortseg("pad43-24", w, 3);
	w[3] = a5;
	shortseg("pad43", w, 4);
	w[0] = fp(0, 8, 1);
	w[1] = 0x20;
	shortseg("kind0-16", w, 2);
	w[0] = lp(0, 1, 80);
	w[1] = one1;
	shortseg("bit80", w, 2);
	w[0] = fp(0, 8, 1);
	w[1] = 0x02;
	shortseg("dfar-short", w, 2);
	w[0] = sp(0, 0, 1);
	w[1] = fp(0, 64, 0);
	sfar_oob(w);
	std::memset(w, 0, sizeof w);
	w[0] = sp(0, 0, 2);
	w[1] = fp(0, 64, 0);
	w[2] = sp(0, 1, 0);
	w[3] = 0xaaaaaaaaaaaaaaaaull;
	wide("twofar", w, 4, 4, 0);
	w[1] = fp(0, 64, 1);
	wide("twofar-d", w, 4, 4, 0);
	w[0] = fp(0, 64, 0);
	w[1] = 0x2222222222222222ull;
	wide("rootfar", w, 2, 2, 0);
	w[0] = lp(0, 7, 2);
	w[1] = sp(1, 0, 1);
	w[2] = fp(0, 64, 0);
	w[3] = 0x3333333333333333ull;
	wide("compfar", w, 4, 4, 0);
	w[2] = fp(0, 64, 1);
	wide("compfar-d", w, 4, 4, 0);
	for (int i = 0; i < 8; i++)
		w[i] = a5;
	w[0] = 0x00010007fffffffcull;
	shortseg("off-1-7", w, 8);
	for (int dw = 1; dw <= 3; dw++) {
		for (int ps = 1; ps <= 4; ps++) {
			char name[32];

			for (int i = 0; i < 8; i++)
				w[i] = a5;
			w[0] = sp(-1, dw, ps);
			std::sprintf(name, "offm-%d-%d", dw, ps);
			shortseg(name, w, 8);
		}
	}
	std::memset(w, 0, sizeof w);
	w[0] = 0x00010002fffffffcull;
	w[1] = 0x00010002fffffffcull;
	w[2] = 0x0001000200000000ull;
	w[5] = 2ull | (2684356488ull << 32);
	shortseg("rnd-10", w, 8);
	std::memset(w, 0xff, sizeof w);
	w[0] = lp(0, 2, 9);
	wide("byte9", w, 2, 2, 1);
	w[0] = lp(0, 3, 8);
	wide("two8", w, 2, 2, 1);
	w[0] = lp(0, 4, 6);
	wide("four6", w, 2, 2, 1);
	w[0] = lp(0, 5, 4);
	wide("eight4", w, 2, 2, 1);
	w[0] = 0x5500000001ull;
	wide("list10", w, 4, 4, 1);
	w[0] = 0x0000032200000001ull;
	wide("byte100", w, 4, 4, 1);
	w[0] = 0x8200000001ull;
	wide("raw82", w, 2, 2, 1);
	std::memset(w, 0xff, sizeof w);
	w[0] = fp(0, 8, 1);
	w[1] = fp(0, 24, 0);
	w[2] = lp(0, 5, 10);
	wide("dfar-list", w, 4, 4, 1);
	std::memset(w, 0, sizeof w);
	w[0] = fp(0, 8, 1);
	w[1] = tag;
	w[2] = tag;
	shortseg("dfar24", w, 3);
	w[1] = a5;
	w[2] = a5;
	shortseg("dfar24a5", w, 3);
	w[1] = tag;
	w[2] = 0x2222;
	w[3] = 0x3333;
	shortseg("dfar32", w, 4);
	std::memset(w, 0, sizeof w);
	w[0] = 0x0002000000000000ull;
	w[1] = 0x0000000100000008ull;
	w[2] = 0x0000000000000026ull;
	w[5] = tag;
	w[6] = 0xbbbbbbbbbbbbbbbbull;
	shortseg("share-cover", w, 8);
	std::memset(w, 0xff, sizeof w);
	w[0] = lp(0, 2, 24);
	wide("addr-wrap", w, 8, 2, 1);
	return 0;
}

/* Segment length is n words. Eight bytes past that length stay
 * allocated, so a write past the segment is visible.
 */
static void shortseg(const char *name, uint64_t *in, int n)
{
	size_t bytes = (size_t)n * 8u + 8u;
	pid_t pid = fork();
	int st = 0;
	int i;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	auto *buf = (unsigned char *)std::malloc(bytes);

	std::memset(buf, 0, bytes);
	std::printf("%s\n", name);
	install_sigs();
	got_sig = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		capnp::MallocMessageBuilder builder(
			kj::arrayPtr(reinterpret_cast<capnp::word *>(buf), n));
		auto root = builder.getRoot<capnp::AnyPointer>();

		std::memset(buf + (size_t)n * 8u, 0x5a, 8);
		for (i = 0; i < n; i++)
			store64(buf + i * 8, in[i]);
		try {
			root.clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
	}
	for (i = 0; i < n; i++) {
		uint64_t v = load64(buf + i * 8);

		if (v != in[i])
			std::printf("  w%d %016llx -> %016llx\n", i,
				(unsigned long long)in[i],
				(unsigned long long)v);
	}
	std::printf("  canary %016llx\n",
		(unsigned long long)load64(buf + n * 8));
	std::fflush(stdout);
	_exit(0);
}

/* The segment is 2 words. The allocation continues through the far
 * offset, and those bytes are zero, so the read stays defined.
 */
static void sfar_oob(uint64_t *in)
{
	size_t bytes = 128;
	pid_t pid = fork();
	int st = 0;
	int i;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("sfar-oob child status %d\n", st);
		return;
	}
	auto *buf = (unsigned char *)std::malloc(bytes);

	std::memset(buf, 0, bytes);
	std::printf("sfar-oob\n");
	install_sigs();
	got_sig = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		capnp::MallocMessageBuilder builder(
			kj::arrayPtr(reinterpret_cast<capnp::word *>(buf), 2));
		auto root = builder.getRoot<capnp::AnyPointer>();

		store64(buf + 120, 0x5a5a5a5a5a5a5a5aull);
		store64(buf, in[0]);
		store64(buf + 8, in[1]);
		try {
			root.clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
	}
	for (i = 0; i < 2; i++) {
		uint64_t v = load64(buf + i * 8);

		if (v != in[i])
			std::printf("  w%d %016llx -> %016llx\n", i,
				(unsigned long long)in[i],
				(unsigned long long)v);
	}
	std::printf("  canary %016llx\n",
		(unsigned long long)load64(buf + 120));
	std::fflush(stdout);
	_exit(0);
}

/* The allocation is 512 bytes and stays zero past the segment.
 * A body that runs past the segment is still inside this buffer.
 */
static void wide(const char *name, uint64_t *in, int n, int seglen, int fill)
{
	size_t bytes = 512;
	pid_t pid = fork();
	int st = 0;
	int i;

	if (pid > 0) {
		waitpid(pid, &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			std::printf("%s child status %d\n", name, st);
		return;
	}
	auto *buf = (unsigned char *)std::malloc(bytes);

	std::memset(buf, 0, bytes);
	std::printf("%s\n", name);
	install_sigs();
	got_sig = 0;
	if (sigsetjmp(jmpb, 1) == 0) {
		capnp::MallocMessageBuilder builder(
			kj::arrayPtr(reinterpret_cast<capnp::word *>(buf),
				seglen));
		auto root = builder.getRoot<capnp::AnyPointer>();

		if (fill)
			std::memset(buf, 0xa5, (size_t)n * 8u);
		store64(buf + 504, 0x5a5a5a5a5a5a5a5aull);
		for (i = 0; i < n; i++) {
			if (in[i] != ~(uint64_t)0)
				store64(buf + i * 8, in[i]);
		}
		try {
			root.clear();
			std::printf("  returned\n");
		} catch (const kj::Exception &ex) {
			std::printf("  threw: %s\n", ex.getDescription().cStr());
		} catch (...) {
			std::printf("  threw unknown\n");
		}
	} else {
		std::printf("  signal %d\n", (int)got_sig);
	}
	for (i = 0; i < n; i++) {
		uint64_t v = load64(buf + i * 8);
		uint64_t e = in[i];

		if (fill && in[i] == ~(uint64_t)0)
			e = 0xa5a5a5a5a5a5a5a5ull;
		if (v != e)
			std::printf("  w%d %016llx -> %016llx\n", i,
				(unsigned long long)e,
				(unsigned long long)v);
	}
	std::printf("  canary %016llx\n",
		(unsigned long long)load64(buf + 504));
	std::fflush(stdout);
	_exit(0);
}
