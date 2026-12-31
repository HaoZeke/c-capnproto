/* wire-parity-test.cpp
 *
 * Pointers C++ 1.4.0 rejects must fail here, and pointers it reads
 * must come back with the same bytes. Where the capnp tool is on
 * PATH, builder messages are canonicalised and packed by both and
 * the bytes are compared.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#include "capnp_c.h"
#include "capnp-cli.h"

static void wr32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t) v;
	p[1] = (uint8_t) (v >> 8);
	p[2] = (uint8_t) (v >> 16);
	p[3] = (uint8_t) (v >> 24);
}

static int init_one_seg(struct capn *c, const uint8_t *seg, size_t segsz,
			uint8_t *framed, size_t framed_cap) {
	if (segsz % 8 != 0 || framed_cap < 8 + segsz)
		return -1;
	wr32(framed + 0, 0);
	wr32(framed + 4, (uint32_t) (segsz / 8));
	memcpy(framed + 8, seg, segsz);
	return capn_init_mem(c, framed, 8 + segsz, 0);
}

static std::vector<uint8_t> frame_segs(const std::vector<std::vector<uint8_t>> &segs) {
	uint32_t n = (uint32_t) segs.size();
	uint32_t nwords = ((2 + n) / 2) * 2;
	std::vector<uint8_t> out(nwords * 4, 0);
	wr32(out.data(), n - 1);
	size_t body = 0;
	for (uint32_t i = 0; i < n; i++) {
		wr32(out.data() + 4 * (1 + i), (uint32_t) (segs[i].size() / 8));
		body += segs[i].size();
	}
	out.resize(out.size() + body);
	size_t off = nwords * 4;
	for (uint32_t i = 0; i < n; i++) {
		memcpy(out.data() + off, segs[i].data(), segs[i].size());
		off += segs[i].size();
	}
	return out;
}

static std::vector<uint8_t> canon_bytes(struct capn *src) {
	struct capn dst;
	std::vector<uint8_t> out;
	capn_init_malloc(&dst);
	if (capn_canonicalize(src, &dst) != 0 || dst.seglist == NULL) {
		capn_free(&dst);
		return out;
	}
	out.assign(dst.seglist->data, dst.seglist->data + dst.seglist->len);
	capn_free(&dst);
	return out;
}

static std::vector<uint8_t> write_frame(struct capn *c, int packed) {
	int64_t n = capn_size(c);
	std::vector<uint8_t> out;
	if (n < 0)
		return out;
	/* Packed output is at most a small constant bigger than the
	 * unpacked frame. capn_size is the unpacked size. */
	size_t cap = (size_t) n * 2 + 64;
	out.resize(cap);
	int64_t sz = capn_write_mem(c, out.data(), out.size(), packed);
	if (sz < 0) {
		out.clear();
		return out;
	}
	out.resize((size_t) sz);
	return out;
}

TEST(WireParity, CompositeTagMustBeAStruct) {
	/* Inline composite whose tag is a list pointer. C++ 1.4.0
	 * rejects it: the tag has to be a struct pointer. */
	uint8_t seg[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
		0x01, 0x00, 0x00, 0x00, 0x17, 0x00, 0x00, 0x00,
		0x05, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
		0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	};
	uint8_t framed[8 + sizeof seg];
	struct capn c;
	struct capn dst;

	ASSERT_EQ(0, init_one_seg(&c, seg, sizeof seg, framed, sizeof framed));
	EXPECT_NE(0, capn_validate(&c));
	capn_clear_err(&c);
	capn_ptr root = capn_getp(capn_root(&c), 0, 1);
	ASSERT_EQ(CAPN_STRUCT, root.type);
	EXPECT_EQ(CAPN_NULL, capn_getp(root, 0, 1).type);
	EXPECT_EQ(0, capn_ok(&c));

	capn_init_malloc(&dst);
	EXPECT_NE(0, capn_canonicalize(&c, &dst));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, ValidCompositeListStillReads) {
	/* One element, two data words, tag is a struct pointer. */
	uint8_t seg[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
		0x01, 0x00, 0x00, 0x00, 0x17, 0x00, 0x00, 0x00,
		0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
		0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
	};
	uint8_t framed[8 + sizeof seg];
	struct capn c;

	ASSERT_EQ(0, init_one_seg(&c, seg, sizeof seg, framed, sizeof framed));
	EXPECT_EQ(0, capn_validate(&c));
	EXPECT_EQ(1, capn_ok(&c));
	capn_ptr root = capn_getp(capn_root(&c), 0, 1);
	ASSERT_EQ(CAPN_STRUCT, root.type);
	capn_ptr list = capn_getp(root, 0, 1);
	EXPECT_EQ(CAPN_LIST, list.type);
	EXPECT_EQ(1, list.is_composite_list);
	EXPECT_EQ(1, list.len);
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
}

static void expect_cli_agrees(struct capn *c) {
	if (!capnp_present()) {
		/* The meson suite only builds this file when capnp exists.
		 * A hand-built tree without it still runs the pointer tests. */
		return;
	}
	std::vector<uint8_t> framed = write_frame(c, 0);
	ASSERT_FALSE(framed.empty());
	std::vector<uint8_t> ours = canon_bytes(c);
	ASSERT_FALSE(ours.empty());

	std::vector<std::string> argv;
	argv.push_back(capnp_bin());
	argv.push_back("convert");
	argv.push_back("binary:canonical");
	argv.push_back("--quiet");
	CmdResult got = run_argv(argv, framed.data(), framed.size());
	ASSERT_EQ(0, got.status) << got.err;
	ASSERT_EQ(ours.size(), got.out.size());
	EXPECT_EQ(0, memcmp(ours.data(), got.out.data(), ours.size()));

	std::vector<uint8_t> packed = write_frame(c, 1);
	argv[2] = "binary:packed";
	CmdResult pk = run_argv(argv, framed.data(), framed.size());
	ASSERT_EQ(0, pk.status) << pk.err;
	ASSERT_EQ(packed.size(), pk.out.size());
	EXPECT_EQ(0, memcmp(packed.data(), pk.out.data(), packed.size()));
}

TEST(WireParity, DoubleFarIgnoresANonzeroTagOffset) {
	/* Pad is a far pointer to word 0 of segment 2. The tag is a
	 * struct pointer with offset 1. C++ 1.4.0 reads word 0. */
	std::vector<uint8_t> s0 = {0x06, 0, 0, 0, 0x01, 0, 0, 0};
	std::vector<uint8_t> s1 = {
		0x02, 0, 0, 0, 0x02, 0, 0, 0,
		0x04, 0, 0, 0, 0x01, 0, 0, 0,
	};
	std::vector<uint8_t> s2 = {
		0x11, 0x22, 0x33, 0x44, 0, 0, 0, 0,
		0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
	};
	std::vector<uint8_t> fr = frame_segs({s0, s1, s2});
	struct capn c;
	uint8_t expect[16] = {
		0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
		0x11, 0x22, 0x33, 0x44, 0x00, 0x00, 0x00, 0x00,
	};

	ASSERT_EQ(0, capn_init_mem(&c, fr.data(), fr.size(), 0));
	EXPECT_EQ(0, capn_validate(&c));
	capn_ptr root = capn_getp(capn_root(&c), 0, 1);
	ASSERT_EQ(CAPN_STRUCT, root.type);
	EXPECT_EQ(0x44332211u, capn_read32(root, 0));
	EXPECT_EQ(1, capn_ok(&c));
	std::vector<uint8_t> got = canon_bytes(&c);
	ASSERT_EQ(sizeof expect, got.size());
	EXPECT_EQ(0, memcmp(expect, got.data(), sizeof expect));
	capn_free(&c);
}

TEST(WireParity, DoubleFarCapabilityReadsTheIndex) {
	/* Double far whose tag is a capability, index 4. C++ 1.4.0
	 * reports pointer type capability. */
	std::vector<uint8_t> s0 = {0x06, 0, 0, 0, 0x01, 0, 0, 0};
	std::vector<uint8_t> s1 = {
		0x02, 0, 0, 0, 0x02, 0, 0, 0,
		0x03, 0, 0, 0, 0x04, 0, 0, 0,
	};
	std::vector<uint8_t> s2 = {0, 0, 0, 0, 0, 0, 0, 0};
	std::vector<uint8_t> fr = frame_segs({s0, s1, s2});
	struct capn c;

	ASSERT_EQ(0, capn_init_mem(&c, fr.data(), fr.size(), 0));
	EXPECT_EQ(0, capn_validate(&c));
	capn_ptr root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_INTERFACE, root.type);
	EXPECT_EQ(4, root.cap_idx);
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
}

static void expect_far_cap(const std::vector<uint8_t> &fr, int far) {
	/* C++ 1.6.1 readCapabilityPointer does not follow a far pointer:
	 * getI() throws "Schema mismatch". copyPointer follows it and
	 * writes the capability in place of the far pointer. */
	const uint8_t copied[24] = {
		0, 0, 0, 0, 2, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 1, 0,
		3, 0, 0, 0, 0, 0, 0, 0,
	};
	struct capn c, dst;

	ASSERT_EQ(0, capn_init_mem(&c, fr.data(), fr.size(), 0));
	capn_ptr root = capn_getp(capn_root(&c), 0, 1);
	ASSERT_EQ(CAPN_STRUCT, root.type);
	capn_ptr any = capn_getp(root, 0, 1);
	EXPECT_EQ(CAPN_INTERFACE, any.type);
	EXPECT_EQ(0u, any.cap_idx);
	EXPECT_EQ(1, capn_ok(&c));

	capn_ptr iface = capn_getp(root, 0, 1);
	capn_resolve_interface(&iface);
	EXPECT_EQ(far ? CAPN_NULL : CAPN_INTERFACE, iface.type);
	EXPECT_EQ(far ? 0 : 1, capn_ok(&c));
	capn_clear_err(&c);

	iface = capn_getp(root, 0, 0);
	capn_resolve_interface(&iface);
	EXPECT_EQ(far ? CAPN_NULL : CAPN_INTERFACE, iface.type);
	EXPECT_EQ(far ? 0 : 1, capn_ok(&c));
	capn_clear_err(&c);

	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_setp(capn_root(&dst), 0, root));
	std::vector<uint8_t> out = write_frame(&dst, 0);
	ASSERT_EQ(sizeof copied, out.size());
	EXPECT_EQ(0, memcmp(copied, out.data(), sizeof copied));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, FarPointerToACapabilityIsASchemaMismatch) {
	std::vector<uint8_t> direct = {
		0, 0, 0, 0, 0, 0, 1, 0,
		3, 0, 0, 0, 0, 0, 0, 0,
	};
	/* Same-segment far to word 3, whose pad is capability 0. */
	std::vector<uint8_t> far = {
		0, 0, 0, 0, 0, 0, 1, 0,
		0x1a, 0, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0,
		3, 0, 0, 0, 0, 0, 0, 0,
	};
	/* Double far to segment 1 word 0. The pad is a far pointer to
	 * segment 1 word 2 and a capability tag with index 0. */
	std::vector<uint8_t> s0 = {
		0, 0, 0, 0, 0, 0, 1, 0,
		0x06, 0, 0, 0, 1, 0, 0, 0,
	};
	std::vector<uint8_t> s1 = {
		0x12, 0, 0, 0, 1, 0, 0, 0,
		3, 0, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0,
	};

	expect_far_cap(frame_segs({direct}), 0);
	expect_far_cap(frame_segs({far}), 1);
	expect_far_cap(frame_segs({s0, s1}), 1);
}

static std::string bool_list_bits(uint64_t ptr, uint64_t tag, size_t body_words) {
	static const uint8_t pat[24] = {
		0xa5, 0x3c, 0x0f, 0xf0, 0x81, 0x7e, 0x55, 0xaa,
		0x01, 0x80, 0x02, 0x40, 0x04, 0x20, 0x08, 0x10,
		0xff, 0x00, 0xc3, 0x3c, 0x96, 0x69, 0x11, 0xee,
	};
	std::vector<uint8_t> seg(16, 0);
	seg[6] = 1;
	for (int i = 0; i < 8; i++)
		seg[8 + i] = (uint8_t) (ptr >> (8 * i));
	if (tag) {
		for (int i = 0; i < 8; i++)
			seg.push_back((uint8_t) (tag >> (8 * i)));
	}
	seg.insert(seg.end(), pat, pat + 8 * body_words);
	std::vector<uint8_t> fr = frame_segs({seg});
	struct capn c;
	std::string out;

	if (capn_init_mem(&c, fr.data(), fr.size(), 0) != 0)
		return "init failed";
	capn_list1 l;
	l.p = capn_getp(capn_getp(capn_root(&c), 0, 1), 0, 1);
	capn_resolve_list(&l.p, CAPN_ELEM_BIT);
	if (!capn_ok(&c)) {
		out = "mismatch";
	} else {
		out = "n=" + std::to_string(capn_len(l)) + " [";
		for (int i = 0; i < capn_len(l); i++)
			out += capn_get1(l, i) ? '1' : '0';
		out += "]";
	}
	capn_free(&c);
	return out;
}

TEST(WireParity, BoolListFromAWiderListReadsBodyBits) {
	/* Expected strings are C++ 1.6.1 List(Bool) reads of the same
	 * words. C++ reads bit i of the list body at every element size
	 * and refuses void, pointer and composite lists. */
	auto lp = [](uint64_t es, uint64_t n) {
		return 1u | (es << 32) | (n << 35);
	};
	EXPECT_EQ("n=10 [1010010100]", bool_list_bits(lp(1, 10), 0, 1));
	EXPECT_EQ("mismatch", bool_list_bits(lp(0, 3), 0, 0));
	EXPECT_EQ("n=10 [1010010100]", bool_list_bits(lp(2, 10), 0, 2));
	EXPECT_EQ("n=3 [101]", bool_list_bits(lp(2, 3), 0, 1));
	EXPECT_EQ("n=5 [10100]", bool_list_bits(lp(3, 5), 0, 2));
	EXPECT_EQ("n=3 [101]", bool_list_bits(lp(4, 3), 0, 2));
	EXPECT_EQ("n=3 [101]", bool_list_bits(lp(5, 3), 0, 3));
	EXPECT_EQ("n=1 [1]", bool_list_bits(lp(5, 1), 0, 1));
	EXPECT_EQ("mismatch", bool_list_bits(lp(6, 2), 0, 2));
	EXPECT_EQ("mismatch",
		  bool_list_bits(lp(7, 2), (2u << 2) | (UINT64_C(1) << 32), 2));
}

TEST(WireParity, CanonicalFormRefusesACapability) {
	/* Root capability, then a struct whose only pointer is one.
	 * C++ 1.4.0 refuses both with "Cannot create a canonical
	 * message with a capability". */
	const uint8_t root_cap[] = {0x03, 0, 0, 0, 0x04, 0, 0, 0};
	const uint8_t nested[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x03, 0, 0, 0, 0x04, 0, 0, 0,
	};
	uint8_t framed[64];
	struct capn c, dst;

	ASSERT_EQ(0, init_one_seg(&c, root_cap, sizeof root_cap, framed, sizeof framed));
	capn_init_malloc(&dst);
	EXPECT_NE(0, capn_canonicalize(&c, &dst));
	capn_free(&dst);
	capn_free(&c);

	ASSERT_EQ(0, init_one_seg(&c, nested, sizeof nested, framed, sizeof framed));
	capn_init_malloc(&dst);
	EXPECT_NE(0, capn_canonicalize(&c, &dst));
	capn_free(&dst);
	capn_free(&c);
}

static capn_text text_def(void) {
	capn_text t;
	memset(&t, 0, sizeof t);
	t.str = "hi";
	t.len = 2;
	return t;
}

TEST(WireParity, TextWithoutATerminatorSetsDecodeErr) {
	/* One byte, no NUL. C++ 1.4.0 throws. A wire-null pointer
	 * still returns the default and leaves capn_ok set. */
	const uint8_t bad[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x01, 0, 0, 0, 0x0a, 0, 0, 0,
		0x41, 0, 0, 0, 0, 0, 0, 0,
	};
	const uint8_t good[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x01, 0, 0, 0, 0x12, 0, 0, 0,
		0x41, 0, 0, 0, 0, 0, 0, 0,
	};
	const uint8_t absent[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x00, 0, 0, 0, 0x00, 0, 0, 0,
	};
	uint8_t framed[64];
	struct capn c;
	capn_text got;

	ASSERT_EQ(0, init_one_seg(&c, bad, sizeof bad, framed, sizeof framed));
	got = capn_get_text(capn_getp(capn_root(&c), 0, 1), 0, text_def());
	EXPECT_EQ(0, capn_ok(&c));
	EXPECT_STREQ("hi", got.str);
	EXPECT_EQ(2, got.len);
	capn_free(&c);

	ASSERT_EQ(0, init_one_seg(&c, good, sizeof good, framed, sizeof framed));
	got = capn_get_text(capn_getp(capn_root(&c), 0, 1), 0, text_def());
	EXPECT_EQ(1, capn_ok(&c));
	ASSERT_NE(nullptr, got.str);
	EXPECT_EQ(1, got.len);
	EXPECT_EQ('A', got.str[0]);
	capn_free(&c);

	ASSERT_EQ(0, init_one_seg(&c, absent, sizeof absent, framed, sizeof framed));
	got = capn_get_text(capn_getp(capn_root(&c), 0, 1), 0, text_def());
	EXPECT_EQ(1, capn_ok(&c));
	EXPECT_STREQ("hi", got.str);
	capn_free(&c);
}

TEST(WireParity, DataThatIsNotBytesSetsDecodeErr) {
	/* A struct where Data was expected. C++ 1.4.0 throws a schema
	 * mismatch. A wire-null pointer and a byte list stay quiet. */
	const uint8_t bad[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x00, 0, 0, 0, 0x01, 0, 0, 0,
		0x11, 0x22, 0x33, 0x44, 0, 0, 0, 0,
	};
	const uint8_t one[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x01, 0, 0, 0, 0x0a, 0, 0, 0,
		0x41, 0, 0, 0, 0, 0, 0, 0,
	};
	const uint8_t empty[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x01, 0, 0, 0, 0x02, 0, 0, 0,
	};
	const uint8_t absent[] = {
		0x00, 0, 0, 0, 0x00, 0, 0x01, 0,
		0x00, 0, 0, 0, 0x00, 0, 0, 0,
	};
	uint8_t framed[64];
	struct capn c;
	capn_data got;

	ASSERT_EQ(0, init_one_seg(&c, bad, sizeof bad, framed, sizeof framed));
	got = capn_get_data(capn_getp(capn_root(&c), 0, 1), 0);
	EXPECT_EQ(0, capn_ok(&c));
	EXPECT_EQ(CAPN_NULL, got.p.type);
	capn_free(&c);

	ASSERT_EQ(0, init_one_seg(&c, one, sizeof one, framed, sizeof framed));
	got = capn_get_data(capn_getp(capn_root(&c), 0, 1), 0);
	EXPECT_EQ(1, capn_ok(&c));
	EXPECT_EQ(CAPN_LIST, got.p.type);
	EXPECT_EQ(1, got.p.len);
	ASSERT_NE(nullptr, got.p.data);
	EXPECT_EQ(0x41, (unsigned char) got.p.data[0]);
	capn_free(&c);

	ASSERT_EQ(0, init_one_seg(&c, empty, sizeof empty, framed, sizeof framed));
	got = capn_get_data(capn_getp(capn_root(&c), 0, 1), 0);
	EXPECT_EQ(1, capn_ok(&c));
	EXPECT_EQ(CAPN_LIST, got.p.type);
	EXPECT_EQ(0, got.p.len);
	capn_free(&c);

	ASSERT_EQ(0, init_one_seg(&c, absent, sizeof absent, framed, sizeof framed));
	got = capn_get_data(capn_getp(capn_root(&c), 0, 1), 0);
	EXPECT_EQ(1, capn_ok(&c));
	EXPECT_EQ(CAPN_NULL, got.p.type);
	capn_free(&c);
}

TEST(WireParity, BuilderMessagesMatchTheCapnpTool) {
	std::mt19937 rng(0xC0FFEE);
	for (int n = 0; n < 20; n++) {
		struct capn c;
		capn_init_malloc(&c);
		struct capn_segment *seg = capn_root(&c).seg;
		int dw = (int) (rng() % 4) * 8;
		int pw = (int) (rng() % 3);
		capn_ptr st = capn_new_struct(seg, dw, pw);
		ASSERT_EQ(CAPN_STRUCT, st.type);
		if (dw >= 4)
			capn_write32(st, 0, rng());
		if (pw > 0) {
			char buf[8];
			int len = (int) (rng() % 6);
			for (int i = 0; i < len; i++)
				buf[i] = (char) ('a' + (rng() % 26));
			buf[len] = 0;
			capn_text tx;
			tx.str = buf;
			tx.len = len;
			tx.seg = NULL;
			ASSERT_EQ(0, capn_set_text(st, 0, tx));
		}
		if (pw > 1) {
			int count = (int) (rng() % 5);
			capn_ptr list = capn_new_struct_list(st.seg, count, 8, 0);
			ASSERT_EQ(CAPN_LIST, list.type);
			for (int i = 0; i < count; i++) {
				capn_ptr el = capn_getp(list, i, 0);
				capn_write32(el, 0, rng());
			}
			ASSERT_EQ(0, capn_setp(st, 1, list));
		}
		ASSERT_EQ(0, capn_set_root(&c, st));
		expect_cli_agrees(&c);
		capn_free(&c);
	}
}

static int load_frame(struct capn *c, const uint8_t *b, size_t n)
{
	return capn_init_mem(c, (uint8_t *) b, n, 0);
}

static void expect_empty_struct_canon(const uint8_t *frame, size_t n,
				       const uint8_t *canon, size_t cn)
{
	struct capn c, dst;
	capn_ptr root;

	ASSERT_EQ(0, load_frame(&c, frame, n));
	EXPECT_EQ(0, capn_validate(&c));
	EXPECT_EQ(1, capn_ok(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	if (root.ptrs == 1 && root.datasz == 0) {
		capn_ptr child = capn_getp(root, 0, 1);
		EXPECT_EQ(CAPN_STRUCT, child.type);
		EXPECT_EQ(0u, child.datasz);
		EXPECT_EQ(0u, child.ptrs);
	} else {
		EXPECT_EQ(CAPN_STRUCT, root.type);
		EXPECT_EQ(0u, root.datasz);
		EXPECT_EQ(0u, root.ptrs);
	}
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_NE(nullptr, dst.seglist);
	ASSERT_EQ(cn, dst.seglist->len);
	EXPECT_EQ(0, memcmp(canon, dst.seglist->data, cn));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, EmptyStructThroughAFarStaysAStruct) {
	/* Double far, empty struct tag, target is word zero.
	 * Offsets 0, 1 and -1. Root and a nested slot. A single
	 * far that lands on a zero word is the same object. */
	const uint8_t dfar0[] = {
		0x02,0,0,0, 0x01,0,0,0, 0x02,0,0,0, 0x01,0,0,0,
		0x06,0,0,0, 0x01,0,0,0,
		0x02,0,0,0, 0x02,0,0,0, 0x00,0,0,0, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	const uint8_t dfar1[] = {
		0x02,0,0,0, 0x01,0,0,0, 0x02,0,0,0, 0x01,0,0,0,
		0x06,0,0,0, 0x01,0,0,0,
		0x02,0,0,0, 0x02,0,0,0, 0x04,0,0,0, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	const uint8_t dfarm[] = {
		0x02,0,0,0, 0x01,0,0,0, 0x02,0,0,0, 0x01,0,0,0,
		0x06,0,0,0, 0x01,0,0,0,
		0x02,0,0,0, 0x02,0,0,0, 0xfc,0xff,0xff,0xff, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	const uint8_t sfar[] = {
		0x01,0,0,0, 0x01,0,0,0, 0x01,0,0,0, 0x00,0,0,0,
		0x02,0,0,0, 0x01,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	const uint8_t nested[] = {
		0x01,0,0,0, 0x02,0,0,0, 0x01,0,0,0, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0x01,0, 0x02,0,0,0, 0x01,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	const uint8_t empty_root[] = {
		0xfc,0xff,0xff,0xff, 0x00,0,0,0,
	};
	const uint8_t empty_nest[] = {
		0x00,0,0,0, 0x00,0,0x01,0,
		0xfc,0xff,0xff,0xff, 0x00,0,0,0,
	};

	expect_empty_struct_canon(dfar0, sizeof dfar0, empty_root, sizeof empty_root);
	expect_empty_struct_canon(dfar1, sizeof dfar1, empty_root, sizeof empty_root);
	expect_empty_struct_canon(dfarm, sizeof dfarm, empty_root, sizeof empty_root);
	expect_empty_struct_canon(sfar, sizeof sfar, empty_root, sizeof empty_root);
	expect_empty_struct_canon(nested, sizeof nested, empty_nest, sizeof empty_nest);
}

TEST(WireParity, EmptyStructInTheFirstSlotIsNotACycle) {
	/* Struct with no data word. Slot zero holds an empty struct
	 * whose offset is -1, so the child starts on the parent's word. */
	const uint8_t frame[] = {
		0x00,0,0,0, 0x02,0,0,0,
		0x00,0,0,0, 0x00,0,0x01,0,
		0xfc,0xff,0xff,0xff, 0x00,0,0,0,
	};
	const uint8_t canon[] = {
		0x00,0,0,0, 0x00,0,0x01,0,
		0xfc,0xff,0xff,0xff, 0x00,0,0,0,
	};
	expect_empty_struct_canon(frame, sizeof frame, canon, sizeof canon);
}

TEST(WireParity, ZeroSizeCompositeMatchesTheTraversalBoundary) {
	auto frame = [](uint32_t L) {
		std::vector<uint8_t> b(40, 0);
		wr32(b.data() + 4, 4);
		wr32(b.data() + 12, 0x00010000);
		wr32(b.data() + 16, 1);
		wr32(b.data() + 20, 0x0f);
		wr32(b.data() + 24, L << 2);
		return b;
	};
	struct capn c;
	std::vector<uint8_t> ok = frame(8388603);
	std::vector<uint8_t> over = frame(8388604);
	ASSERT_EQ(0, load_frame(&c, ok.data(), ok.size()));
	EXPECT_EQ(0, capn_validate(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, over.data(), over.size()));
	EXPECT_NE(0, capn_validate(&c));
	capn_free(&c);
}

TEST(WireParity, ZeroSizeCompositeChargesTheTraversalLimit) {
	/* 16777216 zero-size composite elements and one padding word.
	 * The padding made the old charge look like eight bytes. */
	const uint8_t huge[] = {
		0x00,0,0,0, 0x04,0,0,0,
		0x00,0,0,0, 0x00,0,0x01,0,
		0x01,0,0,0, 0x0f,0,0,0,
		0x00,0,0,0x04, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	/* Two elements, one padding word: still inside the limit. */
	const uint8_t small[] = {
		0x00,0,0,0, 0x04,0,0,0,
		0x00,0,0,0, 0x00,0,0x01,0,
		0x01,0,0,0, 0x0f,0,0,0,
		0x08,0,0,0, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	struct capn c;
	capn_ptr root, list;

	ASSERT_EQ(0, load_frame(&c, huge, sizeof huge));
	EXPECT_NE(0, capn_validate(&c));
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);

	ASSERT_EQ(0, load_frame(&c, small, sizeof small));
	EXPECT_EQ(0, capn_validate(&c));
	EXPECT_EQ(1, capn_ok(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	list = capn_getp(root, 0, 1);
	EXPECT_EQ(CAPN_LIST, list.type);
	EXPECT_EQ(2, list.len);
	capn_free(&c);
}

TEST(WireParity, VoidListBoundaryMatchesTheRootRead) {
	/* 8388606 still fits. 8388607 is one word over a root read. */
	const uint8_t fit[] = {
		0,0,0,0, 1,0,0,0,
		1,0,0,0, 0xf0,0xff,0xff,0x03,
	};
	const uint8_t over[] = {
		0,0,0,0, 1,0,0,0,
		1,0,0,0, 0xf8,0xff,0xff,0x03,
	};
	struct capn c, dst;
	capn_ptr root;

	ASSERT_EQ(0, load_frame(&c, fit, sizeof fit));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_LIST, root.type);
	EXPECT_EQ(8388606, root.len);
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);

	ASSERT_EQ(0, load_frame(&c, fit, sizeof fit));
	capn_init_malloc(&dst);
	EXPECT_EQ(0, capn_set_root(&dst, capn_root(&c)));
	capn_free(&dst);
	capn_free(&c);

	ASSERT_EQ(0, load_frame(&c, over, sizeof over));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_NULL, root.type);
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);

	ASSERT_EQ(0, load_frame(&c, over, sizeof over));
	capn_init_malloc(&dst);
	EXPECT_NE(0, capn_set_root(&dst, capn_root(&c)));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, SeveralEmptyVoidListsFit) {
	/* Three million empty void lists. Each used to add sixteen bytes. */
	const uint32_t n = 3000000;
	const uint32_t words = 1u + n;
	std::vector<uint8_t> b(8u + (size_t) words * 8u, 0);
	wr32(b.data() + 4, words);
	wr32(b.data() + 8, 1);
	wr32(b.data() + 12, (n << 3) | 6);
	for (uint32_t i = 0; i < n; i++)
		b[16 + (size_t) i * 8] = 1;
	struct capn c;
	capn_ptr root, elem;
	ASSERT_EQ(0, load_frame(&c, b.data(), b.size()));
	EXPECT_EQ(0, capn_validate(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_PTR_LIST, root.type);
	EXPECT_EQ((int) n, root.len);
	elem = capn_getp(root, 0, 1);
	EXPECT_EQ(CAPN_LIST, elem.type);
	EXPECT_EQ(0, elem.len);
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
}

TEST(WireParity, TwoLargeVoidListsFit) {
	/* Two void lists of 4194302. The pair fills the default budget. */
	const uint8_t frame[] = {
		0,0,0,0, 3,0,0,0,
		0,0,0,0, 0,0,2,0,
		5,0,0,0, 0xf0,0xff,0xff,1,
		1,0,0,0, 0xf0,0xff,0xff,1,
	};
	struct capn c;
	capn_ptr root, a, b;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(0, capn_validate(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	a = capn_getp(root, 0, 1);
	b = capn_getp(root, 1, 1);
	EXPECT_EQ(CAPN_LIST, a.type);
	EXPECT_EQ(4194302, a.len);
	EXPECT_EQ(CAPN_LIST, b.type);
	EXPECT_EQ(4194302, b.len);
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
}

static int canon_words(const uint8_t *frame, size_t n, size_t words)
{
	struct capn src, dst;
	int rc;

	if (capn_init_mem(&src, (uint8_t *) frame, n, 0) != 0)
		return -2;
	if (words)
		src.traversal_limit = words * 8;
	src.traversal_used = 0;
	capn_init_malloc(&dst);
	rc = capn_canonicalize(&src, &dst);
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

TEST(WireParity, CanonicalVoidListMatchesTheCopyBudget) {
	/* A struct holding a 22-element void list. C++ canonicalize
	 * needs 24 words: the root pointer and one word per element.
	 * The two longer frames are void and zero-stride lists that
	 * setRoot rejects and canonicalize accepts at the default limit. */
	const uint8_t small[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0xb0,0,0,0,
	};
	const uint8_t voids[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0xf0,0xff,0xff,0x03,
	};
	const uint8_t zcomp[] = {
		0,0,0,0, 3,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 7,0,0,0,
		0xf4,0xff,0xff,0x01, 0,0,0,0,
	};

	EXPECT_NE(0, canon_words(small, sizeof small, 23));
	EXPECT_EQ(0, canon_words(small, sizeof small, 24));
	EXPECT_EQ(0, canon_words(voids, sizeof voids, 0));
	EXPECT_EQ(0, canon_words(zcomp, sizeof zcomp, 0));
}

TEST(WireParity, TwoZeroStrideCompositeListsFit) {
	/* Two zero-stride composite lists of 4194301. */
	const uint8_t frame[] = {
		0,0,0,0, 5,0,0,0,
		0,0,0,0, 0,0,2,0,
		5,0,0,0, 7,0,0,0,
		5,0,0,0, 7,0,0,0,
		0xf4,0xff,0xff,0, 0,0,0,0,
		0xf4,0xff,0xff,0, 0,0,0,0,
	};
	struct capn c;
	capn_ptr root, a, b;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(0, capn_validate(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	a = capn_getp(root, 0, 1);
	b = capn_getp(root, 1, 1);
	EXPECT_EQ(CAPN_LIST, a.type);
	EXPECT_EQ(4194301, a.len);
	EXPECT_EQ(CAPN_LIST, b.type);
	EXPECT_EQ(4194301, b.len);
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
}

TEST(WireParity, CompositeTagCountUsesTwentyNineBits) {
	/* Bit 31 of the tag is outside the 29-bit element count. */
	const uint8_t frame[] = {
		0x00,0,0,0, 0x04,0,0,0,
		0x00,0,0,0, 0x00,0,0x01,0,
		0x01,0,0,0, 0x0f,0,0,0,
		0x04,0,0,0x80, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	const uint8_t canon[] = {
		0x00,0,0,0, 0x00,0,0x01,0,
		0x01,0,0,0, 0x07,0,0,0,
		0x04,0,0,0, 0x00,0,0,0,
	};
	struct capn c, dst;
	capn_ptr list;

	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	list = capn_getp(capn_getp(capn_root(&c), 0, 1), 0, 1);
	EXPECT_EQ(1, list.len);
	EXPECT_EQ(0, capn_validate(&c));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_NE(nullptr, dst.seglist);
	ASSERT_EQ(sizeof canon, dst.seglist->len);
	EXPECT_EQ(0, memcmp(canon, dst.seglist->data, sizeof canon));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, LandingPadMayRepeatTheDoubleFarBit) {
	/* The landing far has its double-far bit set. The kind is
	 * still far, which is what C++ 1.4.0 checks. */
	const uint8_t frame[] = {
		0x02,0,0,0, 0x01,0,0,0, 0x02,0,0,0, 0x01,0,0,0,
		0x06,0,0,0, 0x01,0,0,0,
		0x06,0,0,0, 0x02,0,0,0, 0x00,0,0,0, 0x01,0,0,0,
		0x11,0x22,0x33,0x44, 0x00,0,0,0,
	};
	const uint8_t canon[] = {
		0x00,0,0,0, 0x01,0,0,0,
		0x11,0x22,0x33,0x44, 0x00,0,0,0,
	};
	struct capn c, dst;
	capn_ptr root;

	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(0, capn_validate(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_STRUCT, root.type);
	EXPECT_EQ(8u, root.datasz);
	EXPECT_EQ(0u, root.ptrs);
	ASSERT_NE(nullptr, root.data);
	EXPECT_EQ(0, memcmp(root.data, "\x11\x22\x33\x44", 4));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_NE(nullptr, dst.seglist);
	ASSERT_EQ(sizeof canon, dst.seglist->len);
	EXPECT_EQ(0, memcmp(canon, dst.seglist->data, sizeof canon));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, OutOfRangeEmptyListIsClamped) {
	const uint8_t byte_list[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0xf1,0xff,0xff,0x0f, 2,0,0,0,
	};
	const uint8_t void_list[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0xf1,0xff,0xff,0x0f, 0x28,0,0,0,
	};
	const uint8_t expect_byte[] = {
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 2,0,0,0,
	};
	const uint8_t ptr_list[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0xf1,0xff,0xff,0x0f, 6,0,0,0,
	};
	const uint8_t expect_void[] = {
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0x28,0,0,0,
	};
	const uint8_t expect_ptr[] = {
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 6,0,0,0,
	};
	struct capn c, dst;
	ASSERT_EQ(0, load_frame(&c, byte_list, sizeof byte_list));
	EXPECT_EQ(0, capn_validate(&c));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_EQ(sizeof expect_byte, dst.seglist->len);
	EXPECT_EQ(0, memcmp(expect_byte, dst.seglist->data, sizeof expect_byte));
	capn_free(&dst);
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, void_list, sizeof void_list));
	EXPECT_EQ(0, capn_validate(&c));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_EQ(sizeof expect_void, dst.seglist->len);
	EXPECT_EQ(0, memcmp(expect_void, dst.seglist->data, sizeof expect_void));
	capn_free(&dst);
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, ptr_list, sizeof ptr_list));
	EXPECT_EQ(0, capn_validate(&c));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_EQ(sizeof expect_ptr, dst.seglist->len);
	EXPECT_EQ(0, memcmp(expect_ptr, dst.seglist->data, sizeof expect_ptr));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, OutOfRangeEmptyStructIsClamped) {
	/* A zero-size struct whose offset leaves the segment. C++
	 * clamps that to the end, and a zero-length object there is
	 * in range. A struct that has bytes is still rejected. */
	const uint8_t direct[] = {
		0x00,0,0,0, 0x01,0,0,0,
		0xbc,0xff,0xfe,0xff, 0x00,0,0,0,
	};
	const uint8_t small[] = {
		0x00,0,0,0, 0x01,0,0,0,
		0xdc,0xff,0xff,0xff, 0x00,0,0,0,
	};
	const uint8_t farw[] = {
		0x01,0,0,0, 0x01,0,0,0, 0x01,0,0,0, 0x00,0,0,0,
		0x02,0,0,0, 0x01,0,0,0,
		0x00,0x04,0,0, 0x00,0,0,0,
	};
	const uint8_t nonempty[] = {
		0x00,0,0,0, 0x01,0,0,0,
		0xbc,0xff,0xfe,0xff, 0x01,0,0,0,
	};
	const uint8_t canon[] = { 0xfc,0xff,0xff,0xff, 0x00,0,0,0 };
	struct capn c;

	expect_empty_struct_canon(direct, sizeof direct, canon, sizeof canon);
	expect_empty_struct_canon(small, sizeof small, canon, sizeof canon);
	expect_empty_struct_canon(farw, sizeof farw, canon, sizeof canon);

	ASSERT_EQ(0, load_frame(&c, nonempty, sizeof nonempty));
	EXPECT_NE(0, capn_validate(&c));
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);
}

TEST(WireParity, EmptyFirstSegmentHasNoRoot) {
	const uint8_t frame[] = {
		1,0,0,0, 0,0,0,0, 1,0,0,0, 0,0,0,0,
		0,0,0,0, 0,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, capn_init_mem(&c, frame, sizeof frame, 0));
	EXPECT_EQ(2, c.segnum);
	EXPECT_NE(0, capn_validate(&c));
	capn_free(&c);
}

TEST(WireParity, ASegmentWithNoRootPointerIsRejected) {
	/* One segment of zero words. The reader is built. The root
	 * read fails, and the packed form is the two zero words of
	 * the header. A one-word null root stays a message. */
	const uint8_t twoblank[] = {
		1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
	};
	const uint8_t empty[] = { 0,0,0,0, 0,0,0,0 };
	const uint8_t nullroot[] = {
		0,0,0,0, 1,0,0,0,
		0,0,0,0, 0,0,0,0,
	};
	const uint8_t packed_empty[] = { 0x00, 0x00 };
	uint8_t buf[32];
	struct capn c;
	int64_t n;

	ASSERT_EQ(0, capn_init_mem(&c, empty, sizeof empty, 0));
	EXPECT_EQ(0, capn_is_canonical(&c));
	EXPECT_EQ(1, capn_ok(&c));
	(void) capn_root(&c);
	EXPECT_EQ(0, capn_ok(&c));
	capn_clear_err(&c);
	n = capn_write_mem(&c, buf, sizeof buf, 1);
	ASSERT_EQ((int64_t) sizeof packed_empty, n);
	EXPECT_EQ(0, memcmp(buf, packed_empty, sizeof packed_empty));
	capn_free(&c);

	/* writeMessage of that segment is the 8-byte header, and the
	 * packed form is two zero bytes. The file and descriptor
	 * writers do the same. */
	ASSERT_EQ(0, capn_init_mem(&c, empty, sizeof empty, 0));
	EXPECT_EQ((int64_t) 8, capn_size(&c));
	{
		int fds[2];
		uint8_t got[8];
		ssize_t rd;
		FILE *fp;
		ASSERT_EQ(0, pipe(fds));
		n = capn_write_fd(&c, write, fds[1], 1);
		ASSERT_EQ((int64_t) 2, n);
		ASSERT_EQ(0, close(fds[1]));
		rd = read(fds[0], got, sizeof got);
		EXPECT_EQ((ssize_t) 2, rd);
		EXPECT_EQ(0, memcmp(got, packed_empty, 2));
		close(fds[0]);
		fp = tmpfile();
		ASSERT_NE(nullptr, fp);
		n = capn_write_fp(&c, fp, 0);
		ASSERT_EQ((int64_t) 8, n);
		ASSERT_EQ(0, fseek(fp, 0, SEEK_SET));
		ASSERT_EQ((size_t) 8, fread(got, 1, 8, fp));
		EXPECT_EQ(0, memcmp(got, empty, 8));
		fclose(fp);
	}
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
	ASSERT_EQ(0, capn_init_mem(&c, twoblank, sizeof twoblank, 0));
	EXPECT_EQ(2, c.segnum);
	capn_free(&c);
	ASSERT_EQ(0, capn_init_mem(&c, nullroot, sizeof nullroot, 0));
	EXPECT_EQ(0, capn_validate(&c));
	EXPECT_EQ(1, capn_ok(&c));
	capn_free(&c);
}

TEST(WireParity, CanonicalFormRequiresAStructRoot) {
	/* A list is a valid message and an invalid canonical root.
	 * A null root stays canonical. */
	const uint8_t listroot[] = {
		0x00,0,0,0, 0x02,0,0,0,
		0x01,0,0,0, 0x0a,0,0,0,
		0x41,0,0,0, 0x00,0,0,0,
	};
	const uint8_t nullroot[] = {
		0,0,0,0, 1,0,0,0,
		0,0,0,0, 0,0,0,0,
	};
	struct capn c, dst;

	ASSERT_EQ(0, load_frame(&c, listroot, sizeof listroot));
	EXPECT_EQ(0, capn_validate(&c));
	capn_init_malloc(&dst);
	EXPECT_NE(0, capn_canonicalize(&c, &dst));
	capn_free(&dst);
	capn_free(&c);

	ASSERT_EQ(0, load_frame(&c, nullroot, sizeof nullroot));
	capn_init_malloc(&dst);
	EXPECT_EQ(0, capn_canonicalize(&c, &dst));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, CopyClearsUnusedBitsInABitList) {
	struct capn src, dst;
	capn_init_malloc(&src);
	struct capn_segment *seg = capn_root(&src).seg;
	capn_list1 bits = capn_new_list1(seg, 3);
	ASSERT_EQ(CAPN_BIT_LIST, bits.p.type);
	ASSERT_NE(nullptr, bits.p.data);
	bits.p.data[0] = (char) 0xf5;
	capn_ptr st = capn_new_struct(seg, 0, 1);
	ASSERT_EQ(0, capn_setp(st, 0, bits.p));
	ASSERT_EQ(0, capn_set_root(&src, st));

	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_set_root(&dst, capn_getp(capn_root(&src), 0, 1)));
	capn_ptr copied = capn_getp(capn_getp(capn_root(&dst), 0, 1), 0, 1);
	ASSERT_EQ(CAPN_BIT_LIST, copied.type);
	ASSERT_NE(nullptr, copied.data);
	EXPECT_EQ(0x05, (unsigned char) copied.data[0]);
	capn_free(&dst);
	capn_free(&src);
}

TEST(WireParity, FlatBytesMatchTheCapnpTool) {
	struct capn c;
	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_ptr st = capn_new_struct(seg, 0, 2);
	capn_text tx = chars_to_text("hi");
	capn_list1 bits = capn_new_list1(seg, 3);
	ASSERT_EQ(CAPN_STRUCT, st.type);
	ASSERT_EQ(CAPN_BIT_LIST, bits.p.type);
	bits.p.data[0] = (char) 0xf5;
	ASSERT_EQ(0, capn_set_text(st, 0, tx));
	ASSERT_EQ(0, capn_setp(st, 1, bits.p));
	ASSERT_EQ(0, capn_set_root(&c, st));

	uint8_t flat[256];
	uint8_t packed[256];
	int64_t fn = capn_write_flat(&c, flat, sizeof flat);
	int64_t pn = capn_write_flat_packed(&c, packed, sizeof packed);
	ASSERT_GT(fn, 8);
	ASSERT_GT(pn, 0);

	/* A null root re-encodes as a canonical empty struct. */
	static const uint8_t null_root[16] = {0,0,0,0, 1,0,0,0};
	struct capn empty;
	uint8_t zeros[8];
	ASSERT_EQ(0, load_frame(&empty, null_root, sizeof null_root));
	EXPECT_EQ(8, capn_write_flat(&empty, zeros, sizeof zeros));
	EXPECT_EQ(0, memcmp(zeros, "\xfc\xff\xff\xff\x00\x00\x00\x00", 8));
	capn_free(&empty);
	/* With no root word C++ throws "Message did not contain a root
	 * pointer." */
	capn_init_malloc(&empty);
	EXPECT_EQ(-1, capn_write_flat(&empty, zeros, sizeof zeros));
	EXPECT_EQ(-1, capn_write_flat_packed(&empty, zeros, sizeof zeros));
	capn_free(&empty);

	if (capnp_present()) {
		std::vector<uint8_t> frame = write_frame(&c, 0);
		ASSERT_FALSE(frame.empty());
		std::vector<std::string> flat_cmd;
		flat_cmd.push_back(capnp_bin());
		flat_cmd.push_back("convert");
		flat_cmd.push_back("binary:flat");
		CmdResult fr = run_argv(flat_cmd, frame.data(), frame.size());
		ASSERT_EQ(0, fr.status) << fr.err;
		ASSERT_EQ((size_t) fn, fr.out.size());
		EXPECT_EQ(0, memcmp(flat, fr.out.data(), (size_t) fn));

		std::vector<std::string> pack_cmd;
		pack_cmd.push_back(capnp_bin());
		pack_cmd.push_back("convert");
		pack_cmd.push_back("binary:flat-packed");
		CmdResult pr = run_argv(pack_cmd, frame.data(), frame.size());
		ASSERT_EQ(0, pr.status) << pr.err;
		ASSERT_EQ((size_t) pn, pr.out.size());
		EXPECT_EQ(0, memcmp(packed, pr.out.data(), (size_t) pn));
	}
	capn_free(&c);
}

TEST(WireParity, FlatWriteRefusesABrokenMessage) {
	/* The same composite the traversal test refuses. Writing it
	 * must not report a short success. */
	const uint8_t huge[] = {
		0x00,0,0,0, 0x04,0,0,0,
		0x00,0,0,0, 0x00,0,0x01,0,
		0x01,0,0,0, 0x0f,0,0,0,
		0x00,0,0,0x04, 0x00,0,0,0,
		0x00,0,0,0, 0x00,0,0,0,
	};
	struct capn c;
	uint8_t out[64];
	ASSERT_EQ(0, capn_init_mem(&c, huge, sizeof huge, 0));
	EXPECT_EQ(-1, capn_write_flat(&c, out, sizeof out));
	capn_free(&c);

	const uint8_t root_cap[] = {0x03, 0, 0, 0, 0x04, 0, 0, 0};
	uint8_t framed[32];
	ASSERT_EQ(0, init_one_seg(&c, root_cap, sizeof root_cap, framed, sizeof framed));
	EXPECT_EQ(-1, capn_write_flat(&c, out, sizeof out));
	capn_free(&c);
}

TEST(WireParity, FlatWriteFitsPastFourKilobytes) {
	struct capn c;
	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_list64 nums = capn_new_list64(seg, 600);
	ASSERT_EQ(CAPN_LIST, nums.p.type);
	capn_set64(nums, 0, 1);
	capn_ptr st = capn_new_struct(seg, 0, 1);
	ASSERT_EQ(0, capn_setp(st, 0, nums.p));
	ASSERT_EQ(0, capn_set_root(&c, st));
	std::vector<uint8_t> flat(8192), packed(8192);
	int64_t n = capn_write_flat(&c, flat.data(), flat.size());
	int64_t p = capn_write_flat_packed(&c, packed.data(), packed.size());
	EXPECT_GT(n, 4000);
	EXPECT_GT(p, 0);
	capn_free(&c);
}

TEST(WireParity, FlatPackedSharedStructFits) {
	struct capn c;
	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_ptr child = capn_new_struct(seg, 8, 0);
	capn_ptr parent = capn_new_struct(seg, 0, 3);
	capn_write32(child, 0, 3);
	ASSERT_EQ(0, capn_setp(parent, 0, child));
	ASSERT_EQ(0, capn_setp(parent, 1, child));
	ASSERT_EQ(0, capn_setp(parent, 2, child));
	ASSERT_EQ(0, capn_set_root(&c, parent));
	uint8_t flat[256], packed[256];
	EXPECT_GT(capn_write_flat(&c, flat, sizeof flat), 8);
	EXPECT_GT(capn_write_flat_packed(&c, packed, sizeof packed), 0);
	capn_free(&c);
}

TEST(WireParity, FlatWriteDuplicatesASharedStruct) {
	struct capn c;
	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_ptr child = capn_new_struct(seg, 8, 0);
	capn_ptr parent = capn_new_struct(seg, 0, 2);
	ASSERT_EQ(CAPN_STRUCT, child.type);
	capn_write32(child, 0, 7);
	ASSERT_EQ(0, capn_setp(parent, 0, child));
	ASSERT_EQ(0, capn_setp(parent, 1, child));
	ASSERT_EQ(0, capn_set_root(&c, parent));
	uint8_t flat[128];
	int64_t n = capn_write_flat(&c, flat, sizeof flat);
	/* One copy of the child is 32 bytes. Both copies are 40. */
	EXPECT_EQ(40, n);
	capn_free(&c);
}

TEST(WireParity, FlatWriteCopiesAListRoot) {
	struct capn c;
	capn_init_malloc(&c);
	capn_list64 nums = capn_new_list64(capn_root(&c).seg, 2);
	ASSERT_NE(CAPN_NULL, nums.p.type);
	capn_set64(nums, 0, 1);
	capn_set64(nums, 1, 2);
	ASSERT_EQ(0, capn_set_root(&c, nums.p));
	uint8_t flat[64];
	EXPECT_EQ(24, capn_write_flat(&c, flat, sizeof flat));
	capn_free(&c);
}

TEST(WireParity, CanonicalPredicateMatchesTheLayout) {
	const uint8_t nullroot[] = {
		0,0,0,0, 1,0,0,0,
		0,0,0,0, 0,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, nullroot, sizeof nullroot));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);

	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_ptr st = capn_new_struct(seg, 8, 0);
	ASSERT_EQ(CAPN_STRUCT, st.type);
	capn_write32(st, 0, 5);
	ASSERT_EQ(0, capn_set_root(&c, st));
	struct capn dst;
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	EXPECT_EQ(1, capn_is_canonical(&dst));
	capn_free(&dst);

	capn_ptr wide = capn_new_struct(seg, 16, 0);
	ASSERT_EQ(CAPN_STRUCT, wide.type);
	capn_write32(wide, 0, 5);
	struct capn hole;
	capn_init_malloc(&hole);
	ASSERT_EQ(0, capn_set_root(&hole, wide));
	EXPECT_EQ(0, capn_is_canonical(&hole));
	capn_free(&hole);
	capn_free(&c);
}

TEST(WireParity, CanonicalCompositeListIsAccepted) {
	struct capn c, dst;
	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_ptr list = capn_new_struct_list(seg, 1, 8, 0);
	ASSERT_EQ(CAPN_LIST, list.type);
	ASSERT_NE(nullptr, list.data);
	capn_write32(list, 0, 9);
	capn_ptr st = capn_new_struct(seg, 0, 1);
	ASSERT_EQ(0, capn_setp(st, 0, list));
	ASSERT_EQ(0, capn_set_root(&c, st));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	EXPECT_EQ(1, capn_is_canonical(&dst));
	capn_free(&dst);
	capn_free(&c);
}

TEST(WireParity, DirtyListPaddingIsNotCanonical) {
	const uint8_t dirty_byte[] = {
		0,0,0,0, 3,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0x1a,0,0,0,
		1,2,3,1, 0,0,0,0,
	};
	const uint8_t clean_byte[] = {
		0,0,0,0, 3,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0x1a,0,0,0,
		1,2,3,0, 0,0,0,0,
	};
	const uint8_t dirty_bits[] = {
		0,0,0,0, 3,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0x59,0,0,0,
		0xee,0x0f,0,0, 0,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, dirty_byte, sizeof dirty_byte));
	EXPECT_EQ(0, capn_is_canonical(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, clean_byte, sizeof clean_byte));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, dirty_bits, sizeof dirty_bits));
	EXPECT_EQ(0, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, VoidListOffsetFollowsTheReadHead) {
	const uint8_t good[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		1,0,0,0, 0x28,0,0,0,
	};
	const uint8_t bad[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0x09,0,0,0, 0,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, good, sizeof good));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
	/* The offset lands past the segment. A void list is clamped to
	 * the end, and that end is the read head, so the form is canonical. */
	ASSERT_EQ(0, load_frame(&c, bad, sizeof bad));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, CanonicalNestingStopsAtSixtyFour) {
	auto nest = [](int depth) {
		std::vector<uint8_t> body((size_t) (depth + 1) * 8, 0);
		for (int i = 0; i < depth; i++) {
			body[(size_t) i * 8] = 1;
			body[(size_t) i * 8 + 4] = 0x0e;
		}
		std::vector<uint8_t> frame(8 + body.size(), 0);
		wr32(frame.data(), 0);
		wr32(frame.data() + 4, (uint32_t) (body.size() / 8));
		memcpy(frame.data() + 8, body.data(), body.size());
		struct capn c;
		EXPECT_EQ(0, capn_init_mem(&c, frame.data(), frame.size(), 0));
		int canon = capn_is_canonical(&c);
		capn_free(&c);
		return canon;
	};
	EXPECT_EQ(1, nest(64));
	EXPECT_EQ(0, nest(65));
}

TEST(WireParity, NullRootCanonicalBytesMatchTheEmptyStruct) {
	const uint8_t nullroot[] = {
		0,0,0,0, 1,0,0,0,
		0,0,0,0, 0,0,0,0,
	};
	const uint8_t empty[] = {
		0,0,0,0, 1,0,0,0,
		0xfc,0xff,0xff,0xff, 0,0,0,0,
	};
	struct capn c, dst;
	ASSERT_EQ(0, load_frame(&c, nullroot, sizeof nullroot));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_init_malloc(&dst);
	ASSERT_EQ(0, capn_canonicalize(&c, &dst));
	ASSERT_EQ((size_t) 8, dst.seglist->len);
	EXPECT_EQ(0, memcmp(dst.seglist->data, "\xfc\xff\xff\xff\0\0\0\0", 8));
	capn_free(&dst);
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, empty, sizeof empty));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, EmptyTrailingSegmentStaysCanonical) {
	const uint8_t frame[] = {
		1,0,0,0, 1,0,0,0, 0,0,0,0, 0,0,0,0,
		0xfc,0xff,0xff,0xff, 0,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, ZeroStrideCompositeIsNotCanonical) {
	const uint8_t frame[] = {
		0,0,0,0, 2,0,0,0,
		1,0,0,0, 7,0,0,0,
		0,0,0,4, 0,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(0, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, CanonicalNestingUsesTheReaderLimit) {
	const uint8_t deep[] = {
		0x00,0x00,0x00,0x00,0x07,0x00,0x00,0x00,
		0x00,0x00,0x00,0x00,0x02,0x00,0x01,0x00,
		0x00,0xb2,0xa7,0x00,0x03,0x00,0x00,0x10,
		0x8e,0x00,0x79,0x00,0x0a,0x00,0x00,0x00,
		0x01,0x00,0x00,0x00,0x8a,0x00,0x00,0x00,
		0x8e,0x08,0x4a,0xfa,0xdb,0xd8,0x28,0x6f,
		0xa2,0x4c,0x59,0x96,0x1b,0xa0,0xa3,0x50,
		0x5f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
	};
	struct capn c;

	ASSERT_EQ(0, capn_init_mem(&c, (uint8_t *) deep, sizeof deep, 0));
	c.nesting_limit = 1;
	EXPECT_EQ(0, capn_is_canonical(&c));
	c.nesting_limit = 2;
	c.traversal_used = 0;
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, TwoVoidListsShareTheCanonicalBudget) {
	const uint8_t frame[] = {
		0,0,0,0, 3,0,0,0,
		0,0,0,0, 0,0,2,0,
		5,0,0,0, 0,0x5a,0x62,0x02,
		1,0,0,0, 0,0x5a,0x62,0x02,
	};
	struct capn c;
	const uint8_t one[] = {
		0,0,0,0, 1,0,0,0,
		1,0,0,0, 0xf8,0xff,0xff,0x03,
	};
	const uint8_t one_too_many[] = {
		0,0,0,0, 1,0,0,0,
		1,0,0,0, 0xf8,0xff,0xff,0x07,
	};
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(0, capn_is_canonical(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, one, sizeof one));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, one_too_many, sizeof one_too_many));
	EXPECT_EQ(0, capn_is_canonical(&c));
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);
}

static std::vector<uint8_t> one_segment(const std::vector<uint64_t> &words) {
	std::vector<uint8_t> b(8 + words.size() * 8, 0);
	wr32(b.data() + 4, (uint32_t) words.size());
	for (size_t i = 0; i < words.size(); i++)
		for (int j = 0; j < 8; j++)
			b[8 + i * 8 + j] = (uint8_t) (words[i] >> (8 * j));
	return b;
}

static int canonical_state(const std::vector<uint64_t> &words) {
	std::vector<uint8_t> b = one_segment(words);
	struct capn c;
	int r;
	if (capn_init_mem(&c, b.data(), b.size(), 0) != 0)
		return -2;
	r = capn_is_canonical(&c);
	if (!capn_ok(&c))
		r = -1;
	capn_free(&c);
	return r;
}

TEST(WireParity, MalformedInputIsNotJustNonCanonical) {
	/* C++ 1.4.0 `isCanonical` throws when an object cannot be read,
	 * and returns false for far, other, and misplaced pointers. */
	std::vector<uint64_t> chain(66, 0);
	for (int i = 0; i < 64; i++)
		chain[i] = 0x0001000000000000ull;
	chain[64] = 0x0000000100000000ull;
	chain[65] = 1;
	EXPECT_EQ(-1, canonical_state({0x0000000100000040ull}));
	EXPECT_EQ(-1, canonical_state(chain));
	EXPECT_EQ(-1, canonical_state({0x0000000f00000001ull, 0x0000000100000008ull, 5}));
	EXPECT_EQ(-1, canonical_state({0x0000000f00000001ull, 0x0000000100000005ull, 5}));
	EXPECT_EQ(0, canonical_state({0x0000000000000002ull, 0}));
	EXPECT_EQ(0, canonical_state({0x0000000400000003ull}));
	EXPECT_EQ(0, canonical_state({0x0000000000000007ull}));
	EXPECT_EQ(0, canonical_state({0x0000000100000004ull, 0, 5}));
	/* The last pointer of a struct goes through getPointerType(). */
	EXPECT_EQ(-1, canonical_state({0x0001000000000000ull, 7}));
	EXPECT_EQ(-1, canonical_state({0x0001000000000000ull, 0x0000000500000002ull}));
	EXPECT_EQ(-1, canonical_state({0x0001000000000000ull, 0x322}));
	EXPECT_EQ(-1, canonical_state({0x0001000000000000ull, 6}));
	EXPECT_EQ(0, canonical_state({0x0001000000000000ull, 3}));
	EXPECT_EQ(0, canonical_state({0x0001000000000000ull, 2}));
}

TEST(WireParity, ClampedEmptyListIsCanonical) {
	const uint8_t byte_list[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0xf1,0xff,0xff,0x0f, 2,0,0,0,
	};
	const uint8_t void_list[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0xf1,0xff,0xff,0x0f, 0x28,0,0,0,
	};
	const uint8_t ptr_list[] = {
		0,0,0,0, 2,0,0,0,
		0,0,0,0, 0,0,1,0,
		0xf1,0xff,0xff,0x0f, 6,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, byte_list, sizeof byte_list));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, void_list, sizeof void_list));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
	ASSERT_EQ(0, load_frame(&c, ptr_list, sizeof ptr_list));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
}

TEST(WireParity, FarIntoAnEmptySegmentIsRejected) {
	/* The root is a double-far into a zero-word segment. The
	 * walk and a later read both fail. */
	const uint8_t frame[] = {
		1,0,0,0, 3,0,0,0, 0,0,0,0, 0,0,0,0,
		0x0e,0,0,0, 0,0,0,0,
		2,0,0,0, 1,0,0,0,
		0,0,0,0, 0,0,0,0,
	};
	const uint8_t single[] = {
		1,0,0,0, 1,0,0,0, 0,0,0,0, 0,0,0,0,
		0x02,0,0,0, 1,0,0,0,
	};
	struct capn c;
	capn_ptr root;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_NE(0, capn_validate(&c));
	EXPECT_EQ(1, capn_ok(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_NULL, root.type);
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);

	ASSERT_EQ(0, load_frame(&c, single, sizeof single));
	EXPECT_NE(0, capn_validate(&c));
	EXPECT_EQ(1, capn_ok(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_NULL, root.type);
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);
}

TEST(WireParity, EmptyListDoesNotHideALongerList) {
	/* The empty pointer list and the one-element pointer list
	 * start at the same word. The element is a far pointer to
	 * a segment that is not in the message. */
	const uint8_t frame[] = {
		0,0,0,0, 4,0,0,0,
		0,0,0,0, 0,0,0x02,0,
		0x05,0,0,0, 0x06,0,0,0,
		0x01,0,0,0, 0x0e,0,0,0,
		0x02,0,0,0, 0x05,0,0,0,
	};
	struct capn c;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_NE(0, capn_validate(&c));
	capn_free(&c);
}

TEST(WireParity, HugeVoidListExceedsTheTraversalLimit) {
	/* Count 8388608 fills the default limit before the pointer
	 * word is counted, so both the read and the canonical check
	 * refuse it. */
	const uint8_t frame[] = {
		0,0,0,0, 1,0,0,0,
		1,0,0,0, 0,0,0,4,
	};
	struct capn c;
	capn_ptr root;
	ASSERT_EQ(0, load_frame(&c, frame, sizeof frame));
	EXPECT_EQ(0, capn_is_canonical(&c));
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_NULL, root.type);
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);
}

static std::vector<uint8_t> framed_struct_chain(int depth) {
	size_t words = (size_t) depth + 1;
	std::vector<uint8_t> b(8 + words * 8, 0);
	wr32(b.data() + 4, (uint32_t) words);
	for (int i = 0; i < depth - 1; i++)
		b[8 + i * 8 + 6] = 0x01;
	b[8 + (depth - 1) * 8 + 4] = 0x01;
	b[8 + depth * 8] = 0x01;
	return b;
}

static std::vector<uint8_t> framed_comp_chain(int depth) {
	size_t words = (size_t) depth * 2 + 2;
	std::vector<uint8_t> b(8 + words * 8, 0);
	wr32(b.data() + 4, (uint32_t) words);
	for (int i = 0; i < depth; i++) {
		uint8_t *w = b.data() + 8 + i * 16;
		w[0] = 0x01;
		w[4] = 0x0f;
		w[8] = 0x04;
		w[14] = 0x01;
	}
	b[8 + depth * 16 + 4] = 0x01;
	return b;
}

static int copy_frame_root(const std::vector<uint8_t> &frame) {
	struct capn src, dst;
	int rc;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return -2;
	capn_init_malloc(&dst);
	rc = capn_set_root(&dst, capn_root(&src));
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

TEST(WireParity, CompositeElementsSpendANestingLevel) {
	/* C++ 1.4.0 `getStructElement` needs a nesting level for each
	 * element, so 33 list and element hops run out at 64. */
	std::vector<uint8_t> frame = framed_comp_chain(33);
	struct capn c;
	capn_ptr p;

	ASSERT_EQ(0, capn_init_mem(&c, frame.data(), frame.size(), 0));
	p = capn_getp(capn_root(&c), 0, 1);
	for (int i = 0; i < 33 && capn_ok(&c); i++) {
		p = capn_getp(p, 0, 1);
		if (i != 32)
			p = capn_getp(p, 0, 1);
	}
	EXPECT_EQ(CAPN_NULL, p.type);
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);
}

static int copy_frame_root_with_limit(const std::vector<uint8_t> &frame, int limit) {
	struct capn src, dst;
	int rc;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return -2;
	src.nesting_limit = limit;
	capn_init_malloc(&dst);
	dst.nesting_limit = limit;
	rc = capn_set_root(&dst, capn_root(&src));
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

TEST(WireParity, CopyDepthMatchesTheNestingLimit) {
	/* C++ setRoot copies 64 structs and 63 composite lists.
	 * The next level is too deep. */
	std::vector<uint8_t> s64 = framed_struct_chain(64);
	std::vector<uint8_t> s65 = framed_struct_chain(65);
	std::vector<uint8_t> c63 = framed_comp_chain(63);
	std::vector<uint8_t> c64 = framed_comp_chain(64);
	struct capn src, dst;
	uint8_t buf[8192];

	EXPECT_EQ(0, copy_frame_root(s64));
	EXPECT_NE(0, copy_frame_root(s65));
	EXPECT_EQ(0, copy_frame_root(c63));
	EXPECT_NE(0, copy_frame_root(c64));

	ASSERT_EQ(0, capn_init_mem(&src, s64.data(), s64.size(), 0));
	EXPECT_GT(capn_write_flat(&src, buf, sizeof buf), (int64_t) 0);
	capn_free(&src);
	ASSERT_EQ(0, capn_init_mem(&src, s65.data(), s65.size(), 0));
	EXPECT_LT(capn_write_flat(&src, buf, sizeof buf), (int64_t) 0);
	capn_free(&src);
	ASSERT_EQ(0, capn_init_mem(&src, c63.data(), c63.size(), 0));
	EXPECT_GT(capn_write_flat(&src, buf, sizeof buf), (int64_t) 0);
	capn_free(&src);
	ASSERT_EQ(0, capn_init_mem(&src, c64.data(), c64.size(), 0));
	EXPECT_LT(capn_write_flat(&src, buf, sizeof buf), (int64_t) 0);
	capn_free(&src);

	/* A caller can raise the reader limit. Flat copying must carry it
	 * through and copy at that depth. */
	std::vector<uint8_t> s70 = framed_struct_chain(70);
	std::vector<uint8_t> wide(s70.size());
	ASSERT_EQ(0, capn_init_mem(&src, s70.data(), s70.size(), 0));
	src.nesting_limit = 80;
	EXPECT_GT(capn_write_flat(&src, wide.data(), wide.size()), (int64_t) 0);
	capn_free(&src);

	std::vector<uint8_t> s200 = framed_struct_chain(200);
	std::vector<uint8_t> deep(s200.size());
	EXPECT_EQ(0, copy_frame_root_with_limit(s200, 250));
	ASSERT_EQ(0, capn_init_mem(&src, s200.data(), s200.size(), 0));
	src.nesting_limit = 250;
	EXPECT_EQ(1, capn_is_canonical(&src));
	EXPECT_GT(capn_write_flat(&src, deep.data(), deep.size()), (int64_t) 0);
	capn_free(&src);
	ASSERT_EQ(0, capn_init_mem(&src, s200.data(), s200.size(), 0));
	src.nesting_limit = 250;
	capn_init_malloc(&dst);
	EXPECT_EQ(0, capn_canonicalize(&src, &dst));
	capn_free(&src);
	capn_free(&dst);
}

static int copy_with_limits(const std::vector<uint8_t> &frame, int src_limit,
                            int dst_limit) {
	struct capn src, dst;
	int rc;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return -2;
	src.nesting_limit = src_limit;
	capn_init_malloc(&dst);
	dst.nesting_limit = dst_limit;
	rc = capn_set_root(&dst, capn_root(&src));
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

TEST(WireParity, CopyDepthFollowsTheSourceLimit) {
	/* C++ 1.4.0 `setRoot` copies with the source reader's nesting
	 * limit. A builder has no limit of its own. */
	EXPECT_EQ(0, copy_with_limits(framed_struct_chain(65), 500, 0));
	EXPECT_EQ(0, copy_with_limits(framed_struct_chain(499), 500, 0));
	EXPECT_NE(0, copy_with_limits(framed_struct_chain(501), 500, 0));
	EXPECT_NE(0, copy_with_limits(framed_struct_chain(65), 0, 500));
	EXPECT_NE(0, copy_with_limits(framed_struct_chain(20), 10, 0));
}

static int canon_frame(const std::vector<uint8_t> &frame) {
	struct capn src, dst;
	int rc;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return -2;
	capn_init_malloc(&dst);
	rc = capn_canonicalize(&src, &dst);
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

static std::vector<uint8_t> framed_alt_chain(int depth) {
	std::vector<uint8_t> b;
	auto push32 = [&](uint32_t v) {
		for (int i = 0; i < 4; i++)
			b.push_back((uint8_t) ((v >> (8 * i)) & 0xff));
	};
	size_t words = (size_t) depth + 1;
	push32(0);
	push32((uint32_t) words);
	for (int i = 0; i < depth - 1; i++) {
		if ((i % 2) == 0) {
			push32(0);
			push32(0x00010000);
		} else {
			push32(1);
			push32(0x0e);
		}
	}
	if (((depth - 1) % 2) == 0) {
		push32(1);
		push32(0);
	} else {
		push32(0);
		push32(0);
	}
	push32(0);
	push32(0);
	return b;
}

TEST(WireParity, CanonicalDepthMatchesTheNestingLimit) {
	/* C++ canonicalises a struct chain and an alternating
	 * struct and pointer-list chain at depth 64. Depth 65 fails. */
	EXPECT_EQ(0, canon_frame(framed_struct_chain(64)));
	EXPECT_NE(0, canon_frame(framed_struct_chain(65)));
	EXPECT_EQ(0, canon_frame(framed_alt_chain(64)));
	EXPECT_NE(0, canon_frame(framed_alt_chain(65)));
}

TEST(WireParity, RaisedReadCapMatchesTheTraversalLimit) {
	struct capn c, r;
	struct capn_segment *seg;
	capn_list8 list;
	capn_ptr root;
	int64_t n;
	std::vector<uint8_t> buf;

	capn_init_malloc(&c);
	seg = capn_root(&c).seg;
	list = capn_new_list8(seg, 64 * 1024 * 1024);
	ASSERT_EQ(CAPN_LIST, list.p.type);
	list.p.data[0] = 0x5a;
	ASSERT_EQ(0, capn_setp(capn_root(&c), 0, list.p));
	n = capn_size(&c);
	ASSERT_GT(n, (int64_t) (64 * 1024 * 1024));
	buf.resize((size_t) n);
	ASSERT_EQ(n, capn_write_mem(&c, buf.data(), buf.size(), 0));
	capn_free(&c);

	EXPECT_NE(0, capn_init_mem(&r, buf.data(), buf.size(), 0));
	ASSERT_EQ(0, capn_init_mem_max(&r, buf.data(), buf.size(), 0,
				       80u * 1024u * 1024u));
	root = capn_getp(capn_root(&r), 0, 1);
	EXPECT_EQ(CAPN_LIST, root.type);
	EXPECT_EQ(64 * 1024 * 1024, root.len);
	EXPECT_EQ(1, capn_ok(&r));
	EXPECT_EQ(0x5a, (unsigned) root.data[0]);
	capn_free(&r);
}

TEST(WireParity, TwoGigabyteListAllocates) {
	struct capn c;
	capn_list64 list;
	capn_init_malloc(&c);
	list = capn_new_list64(capn_root(&c).seg, 0x10000000);
	EXPECT_EQ(CAPN_LIST, list.p.type);
	EXPECT_EQ(0x10000000, list.p.len);
	ASSERT_NE(nullptr, list.p.data);
	list.p.data[0] = 0x11;
	list.p.data[(size_t) 0x0fffffffu * 8u] = 0x22;
	EXPECT_EQ(0x11, (unsigned char) list.p.data[0]);
	EXPECT_EQ(0x22, (unsigned char) list.p.data[(size_t) 0x0fffffffu * 8u]);
	capn_free(&c);
}

static std::vector<uint8_t> framed_word_composite(uint32_t n) {
	std::vector<uint8_t> b;
	auto push32 = [&](uint32_t v) {
		for (int i = 0; i < 4; i++)
			b.push_back((uint8_t) ((v >> (8 * i)) & 0xff));
	};
	uint32_t data_words = 2u + n;
	push32(0);
	push32(data_words);
	push32(1);
	push32((n << 3) | 7u);
	push32(n << 2);
	push32(1);
	b.resize(8u + (size_t) data_words * 8u, 0);
	b[24 + (n - 1) * 8] = 1;
	return b;
}

static int read_composite(const std::vector<uint8_t> &frame, size_t limit) {
	struct capn c;
	capn_ptr root;
	int ok;
	if (capn_init_mem(&c, frame.data(), frame.size(), 0) != 0)
		return -2;
	c.traversal_limit = limit;
	c.traversal_used = 0;
	root = capn_getp(capn_root(&c), 0, 1);
	ok = (root.type == CAPN_LIST && capn_ok(&c)) ? 0 : -1;
	capn_free(&c);
	return ok;
}

static int canon_limited(const std::vector<uint8_t> &frame, size_t limit) {
	struct capn c;
	if (capn_init_mem(&c, frame.data(), frame.size(), 0) != 0)
		return -2;
	c.traversal_limit = limit;
	c.traversal_used = 0;
	int rc = capn_is_canonical(&c);
	capn_free(&c);
	return rc;
}

TEST(WireParity, NonZeroCompositeChargesTheTagWord) {
	/* Ten words of budget. A one-word struct list of 7 elements is
	 * two root words, the tag, and 7 body words. Eight elements
	 * are one word over. C++ 1.4.0 setRoot rejects that list and
	 * still reports it as canonical. */
	EXPECT_EQ(0, read_composite(framed_word_composite(7), 80));
	EXPECT_NE(0, read_composite(framed_word_composite(8), 80));
	EXPECT_EQ(1, canon_limited(framed_word_composite(8), 80));
	EXPECT_EQ(0, canon_limited(framed_word_composite(9), 80));
}

TEST(WireParity, ByteListChargesAWholeWord) {
	/* One root byte. C++ boundsCheck rounds it up to a word, so the
	 * read costs the two root words plus that word. */
	const uint8_t frame[] = {
		0x00,0x00,0x00,0x00, 0x02,0x00,0x00,0x00,
		0x01,0x00,0x00,0x00, 0x0a,0x00,0x00,0x00,
		0x7f,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
	};
	struct capn c;
	capn_ptr root;

	ASSERT_EQ(0, capn_init_mem(&c, (uint8_t *) frame, sizeof frame, 0));
	c.traversal_limit = 1024;
	c.traversal_used = 0;
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(CAPN_LIST, root.type);
	EXPECT_EQ(1, capn_ok(&c));
	EXPECT_EQ((size_t) 24, c.traversal_used);
	capn_free(&c);

	ASSERT_EQ(0, capn_init_mem(&c, (uint8_t *) frame, sizeof frame, 0));
	c.traversal_limit = 16;
	c.traversal_used = 0;
	root = capn_getp(capn_root(&c), 0, 1);
	EXPECT_EQ(0, capn_ok(&c));
	capn_free(&c);
}

TEST(WireParity, CanonicalCompositeNeedsAnElementLevel) {
	/* A zero-stride composite of two empty structs. isCanonical
	 * does not enter the elements. canonicalize calls
	 * getStructElement, which spends one more nesting level. */
	const uint8_t z2[] = {
		0x00,0x00,0x00,0x00, 0x03,0x00,0x00,0x00,
		0x00,0x00,0x00,0x00, 0x00,0x00,0x01,0x00,
		0x01,0x00,0x00,0x00, 0x07,0x00,0x00,0x00,
		0x08,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
	};
	struct capn src, dst;
	int rc;

	ASSERT_EQ(0, capn_init_mem(&src, (uint8_t *) z2, sizeof z2, 0));
	src.nesting_limit = 2;
	src.traversal_used = 0;
	EXPECT_EQ(1, capn_is_canonical(&src));
	capn_init_malloc(&dst);
	rc = capn_canonicalize(&src, &dst);
	EXPECT_NE(0, rc);
	capn_free(&dst);
	capn_free(&src);

	ASSERT_EQ(0, capn_init_mem(&src, (uint8_t *) z2, sizeof z2, 0));
	src.nesting_limit = 3;
	src.traversal_used = 0;
	capn_init_malloc(&dst);
	rc = capn_canonicalize(&src, &dst);
	EXPECT_EQ(0, rc);
	capn_free(&dst);
	capn_free(&src);
}

TEST(WireParity, PackedRunStopsAtASegmentBoundary) {
	/* The packed bytes are one message whose zero-run crosses a
	 * segment. C++ 1.4.0 rejects that. A message this library
	 * packed itself still reads back. */
	const uint8_t bad[] = {
		0x11,0x02,0x03,0x11,0x04,0x02,0x40,0x02,
		0x11,0x02,0x01,0x11,0x02,0x02,0x11,0x01,
		0xfc,0xff,0xff,0xfb,0x00,0x00,0x00,0x00,
		0xe5,0x8c,0x01,0x85,0xc1,0xe9,0x45,0xc4,
		0x14,0x00,0x00,0x00,0x01,0x00,0x01,0x00,
		0x01,0x07,0x50,0x02,
	};
	struct capn c, w;
	uint8_t packed[64];
	int64_t n;

	EXPECT_NE(0, capn_init_mem(&c, (uint8_t *) bad, sizeof bad, 1));

	capn_init_malloc(&w);
	ASSERT_EQ(CAPN_STRUCT, capn_new_struct(capn_root(&w).seg, 8, 0).type);
	n = capn_write_mem(&w, packed, sizeof packed, 1);
	ASSERT_GT(n, (int64_t) 0);
	EXPECT_EQ(0, capn_init_mem(&c, packed, (size_t) n, 1));
	capn_free(&c);
	capn_free(&w);
}

TEST(WireParity, NullRootIsCanonical) {
	/* One word, and that word is a null root. C++ 1.4.0
	 * MessageReader::isCanonical returns true. Eight zero bytes
	 * with no segment are a different message. */
	const uint8_t frame[] = {
		0x00,0x00,0x00,0x00, 0x01,0x00,0x00,0x00,
		0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
	};
	struct capn c;

	ASSERT_EQ(0, capn_init_mem(&c, (uint8_t *) frame, sizeof frame, 0));
	EXPECT_EQ(1, capn_is_canonical(&c));
	capn_free(&c);
}

static std::vector<uint8_t> framed_alt_full(int depth) {
	std::vector<uint8_t> b;
	auto push32 = [&](uint32_t v) {
		for (int i = 0; i < 4; i++)
			b.push_back((uint8_t) ((v >> (8 * i)) & 0xff));
	};
	push32(0);
	push32((uint32_t) depth + 1);
	for (int i = 0; i < depth; i++) {
		if ((i % 2) == 0) {
			push32(0);
			push32(0x00010000);
		} else {
			push32(1);
			push32(0x0e);
		}
	}
	push32(0);
	push32(0);
	return b;
}

TEST(WireParity, AlternatingChainCanonicalisesAtTheLimit) {
	/* depth pointer words and a trailing null. C++ 1.4.0
	 * canonicalises depth 64 and rejects 65. */
	EXPECT_EQ(0, canon_frame(framed_alt_full(64)));
	EXPECT_NE(0, canon_frame(framed_alt_full(65)));
}

TEST(WireParity, PackedRunCrossesASegmentBoundary) {
	/* Two one-word segments. The zero run covers both bodies.
	 * C++ 1.4.0 reads that as one packed stream. */
	const uint8_t cross[] = {
		0x11,0x01,0x01,0x01,0x01,0x00,0x01,
	};
	struct capn c;

	EXPECT_EQ(0, capn_init_mem(&c, (uint8_t *) cross, sizeof cross, 1));
	EXPECT_EQ(2u, c.segnum);
	capn_free(&c);
}

TEST(WireParity, PackedWriteOfManySegments) {
	/* 510 segments. The packed header is larger than 4096 bytes
	 * and C++ 1.4.0 still reads the stream (its limit is 511). */
	struct capn c, r;
	FILE *f;
	int i, n;

	capn_init_malloc(&c);
	for (i = 0; i < 510; i++) {
		struct capn_segment *s = c.create(c.user, 0, 8);
		ASSERT_NE(nullptr, s);
		memset(s->data, 0, 8);
		s->len = 8;
		capn_append_segment(&c, s);
	}
	f = tmpfile();
	ASSERT_NE(nullptr, f);
	n = capn_write_fp(&c, f, 1);
	EXPECT_GT(n, 0);
	ASSERT_EQ(0, fseek(f, 0, SEEK_SET));
	EXPECT_EQ(0, capn_init_fp(&r, f, 1));
	EXPECT_EQ(510u, r.segnum);
	capn_free(&r);
	capn_free(&c);
	fclose(f);
}

TEST(WireParity, EmptyBufferWritesNoMessage) {
	/* C++ `writeMessage` of a reader with no segments throws
	 * "Tried to serialize uninitialized message". */
	struct capn c;
	uint8_t buf[32];
	int fds[2];
	FILE *fp;

	ASSERT_EQ(0, capn_init_mem(&c, NULL, 0, 0));
	EXPECT_EQ((int64_t) -1, capn_write_mem(&c, buf, sizeof buf, 1));
	EXPECT_EQ((int64_t) -1, capn_write_mem(&c, buf, sizeof buf, 0));
	EXPECT_EQ((int64_t) -1, capn_size(&c));
	ASSERT_EQ(0, pipe(fds));
	EXPECT_EQ(-1, capn_write_fd(&c, write, fds[1], 1));
	close(fds[0]);
	close(fds[1]);
	fp = tmpfile();
	ASSERT_NE(nullptr, fp);
	EXPECT_EQ(-1, capn_write_fp(&c, fp, 0));
	fclose(fp);
	capn_free(&c);
}

TEST(WireParity, EmptyBufferIsAnEmptyMessage) {
	struct capn c;
	capn_ptr root;

	EXPECT_EQ(0, capn_init_mem(&c, NULL, 0, 0));
	root = capn_root(&c);
	EXPECT_EQ(CAPN_NULL, root.type);
	EXPECT_EQ(0, capn_ok(&c));
	EXPECT_EQ(0, capn_is_canonical(&c));
	capn_free(&c);
}

/* Read flat or flat-packed bytes, copy the root struct into a new
 * message and return its framed bytes as hex, the way
 * `capnp convert flat:binary` writes them. "error" when the open fails
 * or the root read sets decode_err. */
static std::string flat_to_frame_hex(const std::string &in, int packed) {
	struct capn c, dst;
	const uint8_t *p = (const uint8_t *) in.data();
	int rc = packed ? capn_init_flat_packed(&c, p, in.size())
			: capn_init_flat(&c, p, in.size());
	if (rc != 0)
		return "error";
	capn_ptr root = capn_getp(capn_root(&c), 0, 1);
	capn_resolve_struct(&root);
	if (!capn_ok(&c)) {
		capn_free(&c);
		return "error";
	}
	capn_init_malloc(&dst);
	if (root.type == CAPN_NULL)
		root = capn_new_struct(capn_root(&dst).seg, 0, 0);
	std::string hex;
	if (capn_setp(capn_root(&dst), 0, root) != 0) {
		hex = "error";
	} else {
		static const char digits[] = "0123456789abcdef";
		for (uint8_t b : write_frame(&dst, 0)) {
			hex += digits[b >> 4];
			hex += digits[b & 15];
		}
	}
	capn_free(&dst);
	capn_free(&c);
	return hex;
}

struct FlatCase {
	const char *name;
	int packed;
	std::string in;
	const char *want;
};

static std::vector<FlatCase> flat_cases(void) {
	/* want is the stdout of `capnp convert flat:binary` or
	 * `flat-packed:binary` from Cap'n Proto C++ 1.6.1, or "error" when
	 * it exits 1. */
	const std::string w("\x00\x00\x00\x00\x01\x00\x00\x00"
			    "\x11\x22\x33\x44\x55\x66\x77\x88", 16);
	const std::string pk("\x10\x01\xff\x11\x22\x33\x44\x55\x66\x77\x88\x00", 12);
	const char *one = "000000000200000000000000010000001122334455667788";
	const char *empty = "0000000001000000fcffffff00000000";
	return {
		{"flat_ok", 0, w, one},
		{"flat_tail1", 0, w + std::string("\xaa", 1), one},
		{"flat_tail7", 0, w + std::string("\xaa\xbb\xcc\xdd\xee\xff\x01", 7), one},
		{"flat_empty", 0, std::string(), "error"},
		{"flat_short7", 0, std::string("\x00\x00\x00\x00\x01\x00\x00", 7), "error"},
		{"flat_rootonly", 0, w.substr(0, 8), "error"},
		{"flat_null_root", 0, std::string(8, '\0'), empty},
		{"flat_extra_word", 0, w + std::string(8, '\0'), one},
		{"flat_oob", 0, std::string("\x00\x00\x00\x00\x02\x00\x00\x00"
					    "\x11\x22\x33\x44\x55\x66\x77\x88", 16), "error"},
		{"packed_ok", 1, pk, one},
		{"packed_empty", 1, std::string(), "error"},
		{"packed_trailing_zero_run", 1, pk + std::string("\x00\x00", 2), one},
		{"packed_trailing_zero_run3", 1, pk + std::string("\x00\x03", 2), one},
		{"packed_missing_count", 1, pk.substr(0, 11), "error"},
		{"packed_short_ff", 1, pk.substr(0, 6), "error"},
		{"packed_tag_short1", 1, std::string("\x10\x01\x03\x11", 4), "error"},
		{"packed_tag_short2", 1, std::string("\x10\x01\x07\x11", 4), "error"},
		{"packed_zero_missing", 1, std::string("\x10\x01\x00", 3), "error"},
		{"packed_raw_short", 1, pk.substr(0, 11) + std::string("\x01\x00\x00", 3), "error"},
		{"packed_single_tag_zero", 1, std::string("\x00\x00", 2), empty},
	};
}

TEST(WireParity, FlatReaderMatchesTheCapnpTool) {
	for (const FlatCase &fc : flat_cases())
		EXPECT_EQ(fc.want, flat_to_frame_hex(fc.in, fc.packed)) << fc.name;

	if (!capnp_present())
		return;
	for (const FlatCase &fc : flat_cases()) {
		std::vector<std::string> argv;
		argv.push_back(capnp_bin());
		argv.push_back("convert");
		argv.push_back(fc.packed ? "flat-packed:binary" : "flat:binary");
		CmdResult r = run_argv(argv, fc.in.data(), fc.in.size());
		std::string got = "error";
		if (r.status == 0) {
			static const char digits[] = "0123456789abcdef";
			got.clear();
			for (unsigned char b : r.out) {
				got += digits[b >> 4];
				got += digits[b & 15];
			}
		}
		EXPECT_EQ(got, flat_to_frame_hex(fc.in, fc.packed)) << fc.name;
	}
}

TEST(WireParity, FlatReaderReadsWhatTheFlatWriterWrites) {
	struct capn c;
	capn_init_malloc(&c);
	struct capn_segment *seg = capn_root(&c).seg;
	capn_ptr st = capn_new_struct(seg, 8, 2);
	capn_list1 bits = capn_new_list1(seg, 3);
	ASSERT_EQ(CAPN_STRUCT, st.type);
	capn_write64(st, 0, UINT64_C(0x0123456789abcdef));
	bits.p.data[0] = (char) 0xf5;
	ASSERT_EQ(0, capn_set_text(st, 0, chars_to_text("hi")));
	ASSERT_EQ(0, capn_setp(st, 1, bits.p));
	ASSERT_EQ(0, capn_set_root(&c, st));

	uint8_t flat[256], packed[256];
	int64_t fn = capn_write_flat(&c, flat, sizeof flat);
	int64_t pn = capn_write_flat_packed(&c, packed, sizeof packed);
	ASSERT_GT(fn, 0);
	ASSERT_GT(pn, 0);
	capn_free(&c);

	/* `capnp convert flat:binary` of those flat bytes, C++ 1.6.1. The
	 * copy masks the 5 unused bits of the bit list. */
	const std::string want =
		"0000000006000000"
		"0000000001000200" "efcdab8967452301"
		"050000001a000000" "0500000019000000"
		"6869000000000000" "0500000000000000";
	EXPECT_EQ(want, flat_to_frame_hex(std::string((char *) flat, (size_t) fn), 0));
	EXPECT_EQ(want, flat_to_frame_hex(std::string((char *) packed, (size_t) pn), 1));

	if (capnp_present()) {
		std::vector<std::string> argv;
		argv.push_back(capnp_bin());
		argv.push_back("convert");
		argv.push_back("");
		for (int k = 0; k < 2; k++) {
			argv[2] = k ? "flat-packed:binary" : "flat:binary";
			CmdResult r = run_argv(argv, k ? packed : flat,
					       (size_t) (k ? pn : fn));
			ASSERT_EQ(0, r.status) << r.err;
			std::string got;
			static const char digits[] = "0123456789abcdef";
			for (unsigned char b : r.out) {
				got += digits[b >> 4];
				got += digits[b & 15];
			}
			EXPECT_EQ(want, got);
		}
	}
}

TEST(WireParity, FlatReaderKeepsTheSizeCap) {
	const size_t cap = (size_t) 64 * 1024 * 1024;
	struct capn c;

	EXPECT_EQ(-1, capn_init_flat(&c, NULL, 8));
	EXPECT_EQ(-1, capn_init_flat_packed(&c, NULL, 2));
	EXPECT_EQ(0, capn_init_flat(&c, NULL, 0));
	capn_free(&c);

	/* Each 0x00 0xff pair unpacks to 256 zero words, 2048 bytes. */
	std::string runs;
	for (size_t i = 0; i < cap / 2048; i++)
		runs.append("\x00\xff", 2);
	ASSERT_EQ(0, capn_init_flat_packed(&c, (const uint8_t *) runs.data(), runs.size()));
	ASSERT_NE(nullptr, c.seglist);
	EXPECT_EQ(cap, c.seglist->len);
	capn_free(&c);
	runs.append("\x00\x00", 2);
	EXPECT_EQ(-1, capn_init_flat_packed(&c, (const uint8_t *) runs.data(), runs.size()));

	std::vector<uint8_t> big(cap + 8, 0);
	EXPECT_EQ(-1, capn_init_flat(&c, big.data(), big.size()));
	/* 7 trailing bytes past 64 MiB are dropped, not counted. */
	ASSERT_EQ(0, capn_init_flat(&c, big.data(), cap + 7));
	EXPECT_EQ(cap, c.seglist->len);
	capn_free(&c);
}

#define CP_SP(off, dw, pw) ((uint64_t) (uint32_t) ((int32_t) (off) * 4) | \
	((uint64_t) (dw) << 32) | ((uint64_t) (pw) << 48))
#define CP_LP(off, es, n) ((uint64_t) (uint32_t) ((int32_t) (off) * 4 + 1) | \
	((uint64_t) (es) << 32) | ((uint64_t) (n) << 35))
#define CP_FP(idx, seg) ((uint64_t) ((uint32_t) (idx) * 8u + 2u) | \
	((uint64_t) (seg) << 32))

static std::vector<uint8_t> seg_bytes(const std::vector<uint64_t> &words) {
	std::vector<uint8_t> b(words.size() * 8, 0);
	for (size_t i = 0; i < words.size(); i++)
		for (int j = 0; j < 8; j++)
			b[i * 8 + j] = (uint8_t) (words[i] >> (8 * j));
	return b;
}

/* Copies the root object of frame into a new message. On success *objs
 * is the number of distinct objects in the copy and *canon its
 * canonical word count. */
static int copy_count(const std::vector<uint8_t> &frame, size_t *objs,
		      size_t *canon) {
	struct capn src, dst, cn;
	int rc;
	*objs = 0;
	*canon = 0;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return -2;
	capn_init_malloc(&dst);
	rc = capn_set_root(&dst, capn_getp(capn_root(&src), 0, 1));
	if (rc == 0) {
		std::vector<capn_ptr> st{capn_getp(capn_root(&dst), 0, 1)};
		std::vector<char *> seen;
		while (!st.empty()) {
			capn_ptr q = st.back();
			st.pop_back();
			if (q.type == CAPN_NULL || std::find(seen.begin(), seen.end(),
							     q.data) != seen.end())
				continue;
			seen.push_back(q.data);
			int n = q.type == CAPN_STRUCT ? (int) q.ptrs :
				q.type == CAPN_PTR_LIST ? q.len : 0;
			for (int i = 0; i < n; i++)
				st.push_back(capn_getp(q, i, 1));
		}
		*objs = seen.size();
		capn_init_malloc(&cn);
		if (capn_canonicalize(&dst, &cn) == 0 && cn.seglist)
			*canon = (size_t) cn.seglist->len / 8;
		capn_free(&cn);
	}
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

TEST(WireParity, CopyRefusesACycle) {
	/* C++ 1.6.1 `AnyPointer::Builder::set` of each source throws
	 * "Message is too deeply-nested or contains cycles". */
	size_t objs, canon;
	/* A struct whose pointer is itself. */
	EXPECT_EQ(-1, copy_count(one_segment({CP_SP(0, 0, 1), CP_SP(-1, 0, 1)}),
				 &objs, &canon));
	/* Two structs that point at each other. */
	EXPECT_EQ(-1, copy_count(one_segment({CP_SP(0, 0, 1), CP_SP(0, 0, 1),
					      CP_SP(-2, 0, 1)}), &objs, &canon));
	/* Through a pointer list. */
	EXPECT_EQ(-1, copy_count(one_segment({CP_SP(0, 0, 1), CP_LP(0, 6, 1),
					      CP_SP(-2, 0, 1)}), &objs, &canon));
	/* Through a composite list element. */
	EXPECT_EQ(-1, copy_count(one_segment({CP_SP(0, 0, 1), CP_LP(0, 7, 1),
					      CP_SP(1, 0, 1), CP_SP(-3, 0, 1)}),
				 &objs, &canon));
	/* Through a far pointer each way. */
	EXPECT_EQ(-1, copy_count(frame_segs({
		seg_bytes({CP_SP(0, 0, 1), CP_FP(0, 1), CP_SP(-2, 0, 1)}),
		seg_bytes({CP_SP(0, 0, 1), CP_FP(2, 0)})}), &objs, &canon));
	/* A double far whose landing pad names the struct that holds it. */
	EXPECT_EQ(-1, copy_count(frame_segs({
		seg_bytes({CP_SP(0, 0, 1), CP_FP(0, 1) | 4u}),
		seg_bytes({CP_FP(1, 0), CP_SP(0, 0, 1)})}), &objs, &canon));
}

TEST(WireParity, CopyDuplicatesASharedObject) {
	/* C++ 1.6.1 copies once per pointer. Two pointers to one leaf
	 * give 3 objects in the copy, and so do a struct and a byte list
	 * over the same word. Both copies are 5 canonical words. */
	size_t objs, canon;
	EXPECT_EQ(0, copy_count(one_segment({CP_SP(0, 0, 2), CP_SP(1, 1, 0),
					     CP_SP(0, 1, 0), 0x1122334455667788ull}),
				&objs, &canon));
	EXPECT_EQ(3u, objs);
	EXPECT_EQ(5u, canon);
	EXPECT_EQ(0, copy_count(one_segment({CP_SP(0, 0, 2), CP_SP(1, 1, 0),
					     CP_LP(0, 2, 8), 0x1122334455667788ull}),
				&objs, &canon));
	EXPECT_EQ(3u, objs);
	EXPECT_EQ(5u, canon);
}

static std::vector<uint8_t> framed_exp_dag(int d) {
	/* d + 1 structs. Both pointers of node i point at node i + 1. */
	std::vector<uint64_t> w(1 + 2 * (size_t) (d + 1), 0);
	w[0] = CP_SP(0, 0, 2);
	for (int i = 0; i < d; i++) {
		w[1 + 2 * i] = CP_SP(1, 0, 2);
		w[2 + 2 * i] = CP_SP(0, 0, 2);
	}
	return one_segment(w);
}

TEST(WireParity, CopyOfASharedGraphSpendsTheTraversalLimit) {
	/* C++ 1.6.1 copies depth 10 as 2047 objects. Depth 21 reads
	 * 8388608 words, the whole default limit, and copies 4194303
	 * objects. Depth 22 and 40 exceed the limit. */
	size_t objs, canon;
	struct capn src, dst;
	std::vector<uint8_t> f;
	EXPECT_EQ(0, copy_count(framed_exp_dag(10), &objs, &canon));
	EXPECT_EQ(2047u, objs);
	EXPECT_EQ(2047u, canon);
	f = framed_exp_dag(21);
	ASSERT_EQ(0, capn_init_mem(&src, f.data(), f.size(), 0));
	capn_init_malloc(&dst);
	EXPECT_EQ(0, capn_set_root(&dst, capn_getp(capn_root(&src), 0, 1)));
	EXPECT_EQ((size_t) 8388608 * 8, src.traversal_used);
	capn_free(&src);
	capn_free(&dst);
	for (int d : {22, 40}) {
		f = framed_exp_dag(d);
		ASSERT_EQ(0, capn_init_mem(&src, f.data(), f.size(), 0));
		capn_init_malloc(&dst);
		EXPECT_EQ(-1, capn_set_root(&dst, capn_getp(capn_root(&src), 0, 1)));
		EXPECT_EQ(0, capn_ok(&src));
		capn_free(&src);
		capn_free(&dst);
	}
}

TEST(WireParity, TwoCopiesOfOneSourceAreSeparate) {
	/* C++ 1.6.1: set two fields from one reader, write the first
	 * copy, and the second still reads 0x88. */
	std::vector<uint8_t> f = one_segment({CP_SP(0, 0, 2), CP_SP(1, 1, 0),
					      CP_SP(0, 1, 0), 0x1122334455667788ull});
	struct capn src, dst;
	capn_ptr leaf, s;
	ASSERT_EQ(0, capn_init_mem(&src, f.data(), f.size(), 0));
	leaf = capn_getp(capn_getp(capn_root(&src), 0, 1), 0, 1);
	capn_init_malloc(&dst);
	s = capn_new_struct(capn_root(&dst).seg, 0, 2);
	ASSERT_EQ(0, capn_setp(capn_root(&dst), 0, s));
	ASSERT_EQ(0, capn_setp(s, 0, leaf));
	ASSERT_EQ(0, capn_setp(s, 1, leaf));
	ASSERT_EQ(0, capn_write8(capn_getp(s, 0, 1), 0, 0x99));
	EXPECT_EQ(0x88, capn_read8(capn_getp(s, 1, 1), 0));
	capn_free(&src);
	capn_free(&dst);
}

/* Copies the root struct of frame into a new builder root. *out gets
 * every word of the builder, segment after segment. */
static int copy_root_words(const std::vector<uint8_t> &frame,
			   std::vector<uint64_t> *out) {
	struct capn src, dst;
	struct capn_segment *g;
	int rc;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return -2;
	capn_init_malloc(&dst);
	rc = capn_setp(capn_root(&dst), 0, capn_getp(capn_root(&src), 0, 1));
	out->clear();
	for (g = dst.seglist; g; g = g->next)
		for (size_t i = 0; i < (size_t) g->len / 8; i++) {
			uint64_t v = 0;
			for (int k = 7; k >= 0; k--)
				v = (v << 8) | (uint8_t) g->data[8 * i + k];
			out->push_back(v);
		}
	capn_free(&src);
	capn_free(&dst);
	return rc;
}

/* S(0 data, 1 ptr) -> List(E)[1], E(1 data, 1 ptr), E.ptr -> next list. */
static std::vector<uint64_t> data_comp_chain(int depth) {
	std::vector<uint64_t> w{CP_SP(0, 0, 1), CP_LP(0, 7, 2)};
	for (int i = 0; i < depth; i++) {
		w.push_back(CP_SP(1, 1, 1));
		w.push_back(0x300u + (uint64_t) i);
		w.push_back(i + 1 < depth ? CP_LP(0, 7, 2) : 0);
	}
	return w;
}

TEST(WireParity, CopyDepthOfADataCompositeChainMatchesTheNestingLimit) {
	/* C++ 1.6.1 setRoot copies 63 of these lists unchanged. At 64 it
	 * throws and keeps the 63-list prefix with a null last pointer. */
	std::vector<uint64_t> c63 = data_comp_chain(63);
	std::vector<uint64_t> got;
	std::vector<uint8_t> f63 = one_segment(c63);
	std::vector<uint8_t> f64 = one_segment(data_comp_chain(64));
	std::vector<uint8_t> buf(f64.size() + 64);
	struct capn src;

	EXPECT_EQ(0, copy_root_words(f63, &got));
	EXPECT_EQ(c63, got);
	EXPECT_EQ(-1, copy_root_words(f64, &got));
	EXPECT_EQ(c63, got);

	ASSERT_EQ(0, capn_init_mem(&src, f63.data(), f63.size(), 0));
	EXPECT_EQ((int64_t) (8 * c63.size()), capn_write_flat(&src, buf.data(), buf.size()));
	capn_free(&src);
	ASSERT_EQ(0, capn_init_mem(&src, f64.data(), f64.size(), 0));
	EXPECT_LT(capn_write_flat(&src, buf.data(), buf.size()), (int64_t) 0);
	capn_free(&src);
}

static uint64_t fnv_words(const std::vector<uint64_t> &w) {
	uint64_t h = 1469598103934665603ull;
	for (uint64_t v : w)
		h = (h ^ v) * 1099511628211ull;
	return h;
}

struct copy_run {
	int rc;
	std::vector<uint64_t> words;
	int again;
};

/* Copies the root struct into a new builder root, which first holds a
 * struct of 1 data word 0x55 and 1 pointer when preset is set. Then
 * copies the same source again into the pointer of a new root struct. */
static copy_run copy_twice(const std::vector<std::vector<uint64_t>> &segs, int preset) {
	std::vector<std::vector<uint8_t>> bytes;
	for (const auto &w : segs)
		bytes.push_back(seg_bytes(w));
	std::vector<uint8_t> frame = frame_segs(bytes);
	struct capn src, dst;
	struct capn_segment *g;
	capn_ptr root, dr;
	copy_run r;

	r.rc = -2;
	r.again = -2;
	if (capn_init_mem(&src, frame.data(), frame.size(), 0) != 0)
		return r;
	root = capn_getp(capn_root(&src), 0, 1);
	capn_init_malloc(&dst);
	dr = capn_root(&dst);
	if (preset) {
		capn_ptr st = capn_new_struct(dr.seg, 8, 1);
		capn_write8(st, 0, 0x55);
		capn_setp(dr, 0, st);
	}
	r.rc = capn_setp(dr, 0, root);
	for (g = dst.seglist; g; g = g->next)
		for (size_t i = 0; i < (size_t) g->len / 8; i++) {
			uint64_t v = 0;
			for (int k = 7; k >= 0; k--)
				v = (v << 8) | (uint8_t) g->data[8 * i + k];
			r.words.push_back(v);
		}
	capn_setp(dr, 0, capn_new_struct(dr.seg, 0, 1));
	r.again = capn_setp(capn_getp(dr, 0, 1), 0, root);
	capn_free(&src);
	capn_free(&dst);
	return r;
}

TEST(WireParity, RefusedCopyKeepsThePartialCopyOfCpp) {
	/* C++ 1.6.1 setRoot follows a cycle until the nesting limit,
	 * throws "Message is too deeply-nested or contains cycles", and
	 * leaves the root pointing at the levels it copied. A chain of 65
	 * structs leaves its 64-level prefix. Word counts and FNV-1a
	 * hashes of the builder words are from that run. A second copy of
	 * the same source fails again. */
	struct row {
		const char *name;
		std::vector<std::vector<uint64_t>> segs;
		int preset;
		size_t words;
		uint64_t fnv;
	};
	std::vector<uint64_t> c65 = {CP_SP(0, 1, 1)};
	for (int i = 0; i < 65; i++) {
		c65.push_back(0x1000u + (uint64_t) i);
		c65.push_back(i + 1 < 65 ? CP_SP(0, 1, 1) : 0);
	}
	const std::vector<row> rows = {
		{"self", {{CP_SP(0, 0, 1), CP_SP(-1, 0, 1)}}, 0, 65, 0xe01b9214f4c35099ull},
		{"self_data", {{CP_SP(0, 1, 1), 0xabcd, CP_SP(-2, 1, 1)}}, 0, 129, 0x24bfb34ee3ea0099ull},
		{"self_data_preset", {{CP_SP(0, 1, 1), 0xabcd, CP_SP(-2, 1, 1)}}, 1, 131, 0xaeb087717495f0d9ull},
		{"two_cycle", {{CP_SP(0, 1, 1), 0xaa, CP_SP(0, 1, 1), 0xbb, CP_SP(-4, 1, 1)}}, 0, 129, 0xf295bec8c3eaef99ull},
		{"inner_self", {{CP_SP(0, 0, 2), CP_SP(1, 1, 0), CP_SP(1, 1, 1), 0x11, 0x22, CP_SP(-2, 1, 1)}}, 0, 130, 0xe53985b99cbe3cbaull},
		{"ptrlist_cycle", {{CP_SP(0, 0, 1), CP_LP(0, 6, 1), CP_SP(-2, 0, 1)}}, 0, 65, 0x74b50fe79d244e19ull},
		{"complist_cycle", {{CP_SP(0, 0, 1), CP_LP(0, 7, 2), CP_SP(1, 1, 1), 0x77, CP_LP(-3, 7, 2)}}, 0, 191, 0x253670e5ac2467ebull},
		{"far_cycle", {{CP_FP(0, 1)}, {CP_SP(0, 1, 1), 0x99, CP_FP(0, 1)}}, 0, 129, 0x0b9cc9aed962e499ull},
		{"dfar_cycle", {{CP_FP(0, 2) | 4u}, {0x98, CP_FP(0, 2) | 4u}, {CP_FP(0, 1), CP_SP(0, 1, 1)}}, 0, 129, 0x721f56269842ef99ull},
		{"chain_65", {c65}, 0, 129, 0x93eba265f5135699ull},
	};
	for (const row &r : rows) {
		copy_run got = copy_twice(r.segs, r.preset);
		EXPECT_EQ(-1, got.rc) << r.name;
		EXPECT_EQ(r.words, got.words.size()) << r.name;
		EXPECT_EQ(r.fnv, fnv_words(got.words)) << r.name;
		EXPECT_EQ(-1, got.again) << r.name;
	}
}

TEST(WireParity, CopyOfOverlappingObjectsMatchesCpp) {
	/* C++ 1.6.1 setRoot copies each object on its own, so an object
	 * that overlaps another is copied, and a list body is copied as
	 * the words it covers. The expected words are from that run. */
	struct row {
		const char *name;
		std::vector<uint64_t> seg;
		std::vector<uint64_t> want;
	};
	const std::vector<row> rows = {
		{"overlap_data", {CP_SP(0, 2, 2), 0x41, 0, 0, CP_LP(-4, 2, 8)},
		 {CP_SP(0, 2, 2), 0x41, 0, 0, CP_LP(0, 2, 8), 0x41}},
		{"overlap_later", {CP_SP(0, 0, 2), CP_LP(1, 2, 16), CP_SP(1, 1, 0), 0x1111, 0x2222},
		 {CP_SP(0, 0, 2), CP_LP(1, 2, 16), CP_SP(2, 1, 0), 0x1111, 0x2222, 0x2222}},
		{"overlap_whole", {CP_SP(0, 1, 1), 0x5, CP_LP(-2, 5, 2)},
		 {CP_SP(0, 1, 1), 0x5, CP_LP(0, 5, 2), 0x5, CP_LP(-2, 5, 2)}},
	};
	for (const row &r : rows) {
		copy_run got = copy_twice({r.seg}, 0);
		EXPECT_EQ(0, got.rc) << r.name;
		EXPECT_EQ(r.want, got.words) << r.name;
		EXPECT_EQ(0, got.again) << r.name;
	}
}

struct copy_job {
	std::vector<uint8_t> frame;
	int rc;
};

static void *copy_job_run(void *p) {
	copy_job *j = (copy_job *) p;
	struct capn src, dst;
	j->rc = -2;
	if (capn_init_mem(&src, j->frame.data(), j->frame.size(), 0) != 0)
		return NULL;
	src.nesting_limit = 30000;
	capn_init_malloc(&dst);
	j->rc = capn_set_root(&dst, capn_getp(capn_root(&src), 0, 1));
	capn_free(&src);
	capn_free(&dst);
	return NULL;
}

TEST(WireParity, DeepCopyRunsOnA64KiBStack) {
	/* Reader nesting limit 30000. C++ 1.6.1 copies a chain of 20000
	 * structs and a chain of 20000 composite lists, and refuses a
	 * struct whose pointer is itself. Its copy recurses and needs
	 * more than 8 MiB of stack for that. */
	copy_job jobs[3];
	jobs[0].frame = framed_struct_chain(20000);
	jobs[1].frame = one_segment({CP_SP(0, 0, 1), CP_SP(-1, 0, 1)});
	jobs[2].frame = one_segment(data_comp_chain(20000));
	for (copy_job &j : jobs) {
		pthread_attr_t at;
		pthread_t th;
		size_t stack = 64 * 1024;
		if (stack < (size_t) PTHREAD_STACK_MIN)
			stack = (size_t) PTHREAD_STACK_MIN;
		ASSERT_EQ(0, pthread_attr_init(&at));
		ASSERT_EQ(0, pthread_attr_setstacksize(&at, stack));
		ASSERT_EQ(0, pthread_create(&th, &at, copy_job_run, &j));
		ASSERT_EQ(0, pthread_join(th, NULL));
		pthread_attr_destroy(&at);
	}
	EXPECT_EQ(0, jobs[0].rc);
	EXPECT_EQ(-1, jobs[1].rc);
	EXPECT_EQ(0, jobs[2].rc);
}

/* Struct i has 2 pointers to struct i + 1, so the copy reads 2^d
 * structs. The last struct has no pointers set. */
static std::vector<uint64_t> binary_dag(int d) {
	std::vector<uint64_t> w(2 * (size_t) (d + 1), 0);
	for (int i = 0; i < d; i++) {
		w[2 * i] = CP_SP(1, 0, 2);
		w[2 * i + 1] = CP_SP(0, 0, 2);
	}
	return w;
}

static int copy_standalone_dag(int d, size_t *bytes) {
	std::vector<uint8_t> b = seg_bytes(binary_dag(d));
	struct capn_segment s;
	struct capn dst;
	capn_ptr st;
	int rc;

	memset(&s, 0, sizeof s);
	s.data = (char *) b.data();
	s.len = s.cap = (int) b.size();
	memset(&st, 0, sizeof st);
	st.type = CAPN_STRUCT;
	st.seg = &s;
	st.data = s.data;
	st.ptrs = 2;
	capn_init_malloc(&dst);
	rc = capn_setp(capn_root(&dst), 0, st);
	*bytes = 0;
	for (struct capn_segment *g = dst.seglist; g; g = g->next)
		*bytes += (size_t) g->len;
	capn_free(&dst);
	return rc;
}

TEST(WireParity, StandaloneSegmentCopyKeepsTheDefaultBudget) {
	/* C++ 1.6.1 has no reader without a limit. The same graph in a
	 * message reader with the default 64 MiB limit is refused. */
	std::vector<uint64_t> w = binary_dag(23);
	std::vector<uint64_t> framed{CP_SP(0, 0, 2)};
	size_t bytes;

	framed.insert(framed.end(), w.begin(), w.end());
	EXPECT_EQ(-1, copy_frame_root(one_segment(framed)));
	EXPECT_EQ(-1, copy_standalone_dag(23, &bytes));
	EXPECT_LE(bytes, (size_t) 72 << 20);
	EXPECT_EQ(0, copy_standalone_dag(8, &bytes));
	/* 511 structs of 16 bytes, plus the root word and any far pads. */
	EXPECT_GE(bytes, 8u + 16u * 511u);
	EXPECT_LE(bytes, 8u + 16u * 511u + 64u);
}

/* Copies the struct that root names into a struct slot and into a
 * composite list element. Returns the 2 results in rs and rl. */
static void copy_into_both(capn_ptr tgt, int *rs, int *rl) {
	struct capn a, b;

	capn_init_malloc(&a);
	capn_init_malloc(&b);
	{
		capn_ptr holder = capn_new_struct(capn_root(&a).seg, 0, 1);
		*rs = capn_setp(holder, 0, tgt);
	}
	{
		capn_ptr list = capn_new_list(capn_root(&b).seg, 1, 0, 1);
		*rl = capn_setp(list, 0, tgt);
	}
	capn_free(&a);
	capn_free(&b);
}

TEST(WireParity, CompositeElementCopyKeepsTheNestingLimit) {
	/* C++ 1.6.1 copyContentFrom into a list element and setRoot
	 * agree: a chain of 64 structs from a reader copies and a chain
	 * of 65 is refused. A builder source gets the same limit. */
	for (int d = 62; d <= 66; d++) {
		std::vector<uint8_t> f = framed_struct_chain(d);
		struct capn src;
		int rs, rl;

		ASSERT_EQ(0, capn_init_mem(&src, f.data(), f.size(), 0));
		copy_into_both(capn_getp(capn_root(&src), 0, 1), &rs, &rl);
		EXPECT_EQ(d <= 64 ? 0 : -1, rs) << d;
		EXPECT_EQ(rs, rl) << d;
		capn_free(&src);
	}
	for (int d = 62; d <= 66; d++) {
		struct capn bld;
		capn_ptr top, cur;
		int rs, rl;

		/* The last struct has data and no pointers, so it takes a
		 * nesting level and no copy stack entry. */
		capn_init_malloc(&bld);
		top = cur = capn_new_struct(capn_root(&bld).seg, 0, 1);
		for (int i = 1; i < d; i++) {
			capn_ptr next = i + 1 < d ? capn_new_struct(cur.seg, 0, 1)
						  : capn_new_struct(cur.seg, 8, 0);
			ASSERT_EQ(0, capn_setp(cur, 0, next));
			cur = next;
		}
		copy_into_both(top, &rs, &rl);
		EXPECT_EQ(d <= 64 ? 0 : -1, rs) << d;
		EXPECT_EQ(rs, rl) << d;
		capn_free(&bld);
	}
}

TEST(WireParity, EmptyStructWithNoDataCopiesIntoAnElement) {
	/* A caller can build an empty struct with no data pointer. The
	 * copy reads no bytes from it and zeroes the element. */
	struct capn dst;
	capn_ptr list, empty;

	capn_init_malloc(&dst);
	list = capn_new_list(capn_root(&dst).seg, 2, 8, 1);
	ASSERT_EQ(CAPN_LIST, list.type);
	memset(list.data, 0x5a, 8);
	memset(list.data + 16, 0x5a, 8);
	memset(&empty, 0, sizeof empty);
	empty.type = CAPN_STRUCT;
	EXPECT_EQ(0, capn_setp(list, 0, empty));
	for (int i = 0; i < 16; i++)
		EXPECT_EQ(0, (uint8_t) list.data[i]) << i;
	EXPECT_EQ(0x5a, (uint8_t) list.data[16]);
	capn_free(&dst);
}
