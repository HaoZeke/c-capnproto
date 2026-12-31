/* capn_write_mem into an output buffer at every offset from 0 to 7.
 * The frame must match the one written at offset 0, byte for byte, in
 * packed and unpacked form, for 1 segment and for 2 segments. The guard
 * byte before the frame and the guard byte at sz must stay unchanged.
 * The packed writer uses bytes after the frame, up to sz, as scratch.
 * Under UBSan, an aligned uint32_t store in the header writer is a
 * misaligned store at offsets 1, 2, 3, 5, 6 and 7. */
#include "capnp_c.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIST_N 600
#define GUARD 0xA5
#define SLACK 64

/* capnp convert binary:binary and binary:packed from C++ 1.6.1 write
 * these bytes for the 1-segment message. */
static const uint8_t frame_1seg[32] = {
	0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
	0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
static const uint8_t packed_1seg[17] = {
	0x10, 0x03, 0x50, 0x01, 0x01, 0xff, 0x88, 0x77, 0x66,
	0x55, 0x44, 0x33, 0x22, 0x11, 0x00, 0x00, 0x00,
};

static uint64_t ref_words[1024];
static uint64_t out_words[1024];

static int build(struct capn *c, int nseg)
{
	capn_ptr root, list;
	int i;

	capn_init_malloc(c);
	root = capn_new_struct(capn_root(c).seg, 8, 1);
	if (root.type != CAPN_STRUCT)
		return -1;
	if (capn_write64(root, 0, 0x1122334455667788ull) != 0)
		return -1;
	if (nseg > 1) {
		/* 4800 bytes do not fit after the root in a 4096-byte segment. */
		list = capn_new_list(root.seg, LIST_N, 8, 0);
		if (list.type != CAPN_LIST)
			return -1;
		for (i = 0; i < LIST_N; i++)
			if (capn_set64((capn_list64){list}, i, (uint64_t) i * 3u) != 0)
				return -1;
		if (capn_setp(root, 0, list) != 0)
			return -1;
	}
	if (capn_setp(capn_root(c), 0, root) != 0)
		return -1;
	return c->segnum == nseg ? 0 : -1;
}

static int check_read(const uint8_t *p, size_t n, int packed, int nseg)
{
	struct capn in;
	capn_ptr root, list;
	int rc = -1;

	if (capn_init_mem(&in, p, n, packed) != 0)
		return -1;
	root = capn_getp(capn_root(&in), 0, 1);
	if (capn_read64(root, 0) != 0x1122334455667788ull)
		goto out;
	if (nseg > 1) {
		list = capn_getp(root, 0, 1);
		if (list.len != LIST_N)
			goto out;
		if (capn_get64((capn_list64){list}, LIST_N - 1) != (uint64_t)(LIST_N - 1) * 3u)
			goto out;
	}
	rc = (int) in.segnum == nseg ? 0 : -1;
out:
	capn_free(&in);
	return rc;
}

static void dump(const char *dir, int nseg, int packed, const uint8_t *p, size_t n)
{
	char path[512];
	FILE *f;

	if (!dir)
		return;
	snprintf(path, sizeof(path), "%s/write-mem-%dseg-%s.bin", dir, nseg,
		packed ? "packed" : "binary");
	f = fopen(path, "wb");
	if (f) {
		fwrite(p, 1, n, f);
		fclose(f);
	}
}

static int run(int nseg, int packed)
{
	struct capn c;
	uint8_t *ref = (uint8_t *) ref_words;
	uint8_t *out = (uint8_t *) out_words;
	int64_t n, m;
	size_t off;
	int bad = 0;

	if (build(&c, nseg) != 0) {
		fprintf(stderr, "build %d segments failed\n", nseg);
		capn_free(&c);
		return 1;
	}
	n = capn_write_mem(&c, ref, sizeof(ref_words), packed);
	if (n <= 0 || (size_t) n + 9 + SLACK > sizeof(out_words)) {
		fprintf(stderr, "aligned write: %lld\n", (long long) n);
		capn_free(&c);
		return 1;
	}
	dump(getenv("WRITE_MEM_ODD_DUMP"), nseg, packed, ref, (size_t) n);
	if (nseg == 1) {
		const uint8_t *want = packed ? packed_1seg : frame_1seg;
		size_t want_n = packed ? sizeof(packed_1seg) : sizeof(frame_1seg);
		if ((size_t) n != want_n || memcmp(ref, want, want_n) != 0) {
			fprintf(stderr, "1 seg packed=%d: frame differs from capnp 1.6.1\n", packed);
			bad = 1;
		}
	}
	if (check_read(ref, (size_t) n, packed, nseg) != 0) {
		fprintf(stderr, "aligned read back failed\n");
		bad = 1;
	}
	for (off = 1; off < 8; off++) {
		memset(out, GUARD, sizeof(out_words));
		m = capn_write_mem(&c, out + off, (size_t) n + SLACK, packed);
		if (m != n || memcmp(out + off, ref, (size_t) n) != 0) {
			fprintf(stderr, "%d seg packed=%d off=%zu: %lld bytes differ from %lld\n",
				nseg, packed, off, (long long) m, (long long) n);
			bad = 1;
			continue;
		}
		if (out[off - 1] != GUARD || out[off + (size_t) n + SLACK] != GUARD) {
			fprintf(stderr, "%d seg packed=%d off=%zu: guard changed\n", nseg, packed, off);
			bad = 1;
		}
		if (check_read(out + off, (size_t) n, packed, nseg) != 0) {
			fprintf(stderr, "%d seg packed=%d off=%zu: read back failed\n", nseg, packed, off);
			bad = 1;
		}
	}
	if (!bad)
		printf("write-mem-%dseg-%s: %lld bytes at offsets 0 to 7\n", nseg,
			packed ? "packed" : "binary", (long long) n);
	capn_free(&c);
	return bad;
}

int main(void)
{
	int bad = 0;

	bad |= run(1, 0);
	bad |= run(1, 1);
	bad |= run(2, 0);
	bad |= run(2, 1);
	return bad;
}
