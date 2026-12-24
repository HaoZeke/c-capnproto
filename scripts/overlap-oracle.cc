/* Build tests/overlap-expect.bin from Cap'n Proto 1.4.0.
 * Each layout runs in a forked child.
 * The segment ends on a guard page.
 * A finished clear stores that child's bytes and returns 0.
 * A throw or a signal stores the input bytes and returns -1.
 * Each record is a flags byte, a mask of nonzero words, and those words.
 */
#include "overlap-layouts.h"

#include <capnp/any.h>
#include <capnp/message.h>
#include <kj/exception.h>

#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

static void wr32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char) v;
	p[1] = (unsigned char) (v >> 8);
	p[2] = (unsigned char) (v >> 16);
	p[3] = (unsigned char) (v >> 24);
}

static void wr64(unsigned char *p, uint64_t v)
{
	wr32(p, (uint32_t) v);
	wr32(p + 4, (uint32_t) (v >> 32));
}

static void clear_end(const uint64_t *words, int pfd)
{
	long page = sysconf(_SC_PAGESIZE);
	size_t bytes = 64;
	char *map = (char *) mmap(nullptr, (size_t) page * 3, PROT_NONE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	char *seg;
	uint64_t out[8];

	if (map == MAP_FAILED)
		_exit(2);
	if (mprotect(map + page, (size_t) page, PROT_READ | PROT_WRITE))
		_exit(2);
	seg = map + (size_t) page * 2 - bytes;
	memset(seg, 0, bytes);
	{
		capnp::word *wp = reinterpret_cast<capnp::word *>(seg);
		kj::ArrayPtr<capnp::word> space(wp, 8);
		capnp::MallocMessageBuilder mb(space);
		auto pre = mb.getRoot<capnp::AnyPointer>();

		pre.initAsAnyList(capnp::ElementSize::EIGHT_BYTES, 7);
		memcpy(seg, words, bytes);
		auto root = mb.getRoot<capnp::AnyPointer>();
		try {
			root.clear();
			memcpy(out, seg, bytes);
			if (write(pfd, "K", 1) != 1)
				_exit(2);
			if (write(pfd, out, sizeof out) != (ssize_t) sizeof out)
				_exit(2);
			_exit(0);
		} catch (const kj::Exception &) {
			if (write(pfd, "T", 1) != 1)
				_exit(2);
			_exit(0);
		}
	}
}

static void child_end(const uint64_t *words, int pfd)
{
	struct rlimit rl;

	rl.rlim_cur = 256 * 1024;
	rl.rlim_max = 256 * 1024;
	setrlimit(RLIMIT_STACK, &rl);
	alarm(2);
	clear_end(words, pfd);
	_exit(2);
}

/* 0 when the child finished the clear.
 * 1 when the child threw or the guard fired.
 * 2 when the child could not be run.
 */
static int end_guard(const uint64_t *words, uint64_t *out)
{
	int p[2];
	pid_t pid;
	int st = 0;
	char tag = 0;

	if (pipe(p))
		return 2;
	pid = fork();
	if (pid < 0)
		return 2;
	if (!pid) {
		close(p[0]);
		child_end(words, p[1]);
	}
	close(p[1]);
	if (read(p[0], &tag, 1) != 1)
		tag = 0;
	if (tag == 'K') {
		if (read(p[0], out, sizeof(uint64_t) * 8) !=
		    (ssize_t) (sizeof(uint64_t) * 8))
			tag = 0;
	}
	close(p[0]);
	waitpid(pid, &st, 0);
	if (tag == 'K' && WIFEXITED(st) && WEXITSTATUS(st) == 0)
		return 0;
	if (tag == 'T' || WIFSIGNALED(st))
		return 1;
	return 2;
}

static void emit(const uint64_t *words, void *ud)
{
	FILE *fp = (FILE *) ud;
	uint64_t got[8];
	unsigned char rec[72];
	int rc;
	int i;
	int len;
	static int n;

	memset(rec, 0, sizeof rec);
	rc = end_guard(words, got);
	if (rc == 2)
		_exit(2);
	rec[0] = rc == 0 ? 1 : 0;
	len = 2;
	for (i = 0; i < 8; i++) {
		uint64_t w = rc == 0 ? got[i] : words[i];

		if (w) {
			rec[1] |= (unsigned char) (1u << i);
			wr64(rec + len, w);
			len += 8;
		}
	}
	if (fwrite(rec, (size_t) len, 1, fp) != 1)
		_exit(2);
	if ((++n % 2000) == 0)
		fprintf(stderr, "oracle %d\n", n);
}

int main(int argc, char **argv)
{
	FILE *fp;

	if (argc != 2)
		return 2;
	fp = fopen(argv[1], "wb");
	if (!fp)
		return 2;
	ov_each_layout(emit, fp);
	if (fclose(fp))
		return 2;
	return 0;
}
