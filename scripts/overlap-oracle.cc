/* Classify each overlap layout with Cap'n Proto 1.4.0 clear().
 * Build twice: g++ -O2 -DNDEBUG and g++ -O0.
 * A child is forked for each layout and for each guard.
 * kind 0: both guards returned the same bytes.
 * kind 1: debug-style throw, bytes unchanged.
 * kind 2: signal or the guards disagreed.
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

struct ov_cls {
	int32_t kind;
	uint64_t w[8];
};

static void clear_mode(const uint64_t *words, int mode, int pfd)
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
	if (mode == 0)
		seg = map + (size_t) page * 2 - bytes;
	else
		seg = map + page;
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
			dprintf(pfd, "K");
			if (write(pfd, out, sizeof out) != (ssize_t) sizeof out)
				_exit(2);
			_exit(0);
		} catch (const kj::Exception &) {
			dprintf(pfd, "T");
			_exit(0);
		}
	}
}

static void one_guard(const uint64_t *words, int mode, int pfd)
{
	struct rlimit rl;

	rl.rlim_cur = 256 * 1024;
	rl.rlim_max = 256 * 1024;
	setrlimit(RLIMIT_STACK, &rl);
	alarm(2);
	clear_mode(words, mode, pfd);
	_exit(2);
}

static int guard_result(const uint64_t *words, int mode, int *threw, uint64_t *out)
{
	int p[2];
	pid_t pid;
	int st = 0;
	char tag = 0;

	*threw = 0;
	if (pipe(p))
		return 2;
	pid = fork();
	if (pid < 0)
		return 2;
	if (!pid) {
		close(p[0]);
		one_guard(words, mode, p[1]);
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
	if (tag == 'T') {
		*threw = 1;
		return 0;
	}
	if (tag == 'K' && WIFEXITED(st) && WEXITSTATUS(st) == 0)
		return 0;
	return 2;
}

static void classify(const uint64_t *words, void *ud)
{
	FILE *fp = (FILE *) ud;
	uint64_t a[8], b[8];
	int ta = 0, tb = 0;
	int ra, rb;
	struct ov_cls rec;
	static int n;

	memset(&rec, 0, sizeof rec);
	ra = guard_result(words, 0, &ta, a);
	rb = guard_result(words, 1, &tb, b);
	if (ra == 0 && rb == 0 && !ta && !tb &&
	    memcmp(a, b, sizeof a) == 0) {
		rec.kind = 0;
		memcpy(rec.w, a, sizeof a);
	} else if (ra == 0 && rb == 0 && ta && tb) {
		rec.kind = 1;
	} else {
		rec.kind = 2;
	}
	if (fwrite(&rec, sizeof rec, 1, fp) != 1)
		_exit(2);
	if ((++n % 1000) == 0)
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
	ov_each_layout(classify, fp);
	if (fclose(fp))
		return 2;
	return 0;
}
