/* Pins the setp and struct-size sentences in docs/orgmode/reference.org. */
#include "capnp_c.h"
#include "capn-dyn.h"
#include "capn-rpc.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;

static void bad(const char *s)
{
	fprintf(stderr, "fail %s\n", s);
	fails++;
}

static uint64_t rd8(const void *p)
{
	uint64_t v;

	memcpy(&v, p, 8);
	return capn_flip64(v);
}

static void put8(void *p, uint64_t v)
{
	uint64_t x = capn_flip64(v);

	memcpy(p, &x, 8);
}

static void overrun(void)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[64];
	capn_ptr root, nil;
	int i, rc;

	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0xAB, sizeof buf);
	seg.data = (char *)buf;
	seg.cap = sizeof buf;
	seg.len = sizeof buf;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	put8(buf, 100ull << 32);
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = (char *)buf;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	rc = capn_setp(root, 0, nil);
	/* On a guard page, C++ 1.4.0 raises SIGSEGV, and the words it
	 * clears first depend on the memset in use. A mapped tail is
	 * cleared. The library returns -1 and leaves every word.
	 */
	if (rc != -1)
		bad("overrun-rc");
	if (rd8(buf) != (100ull << 32))
		bad("overrun-word0");
	for (i = 8; i < 64; i++) {
		if (buf[i] != 0xAB)
			bad("overrun-tail");
	}
}

static void struct_self(void)
{
	struct capn c;
	capn_ptr obj;
	int rc;

	capn_init_malloc(&c);
	obj = capn_new_struct(capn_root(&c).seg, 8, 0);
	if (obj.type != CAPN_STRUCT || obj.data == NULL) {
		bad("struct-alloc");
		capn_free(&c);
		return;
	}
	memset(obj.data, 0x5a, 8);
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || rd8(capn_root(&c).data) != (1ull << 32) || obj.data[0] != 0x5a)
		bad("struct-install");
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || rd8(capn_root(&c).data) != ((1ull << 32) | 4) || obj.data[0] != 0)
		bad("struct-self");
	capn_free(&c);

	capn_init_malloc(&c);
	obj = capn_new_struct(capn_root(&c).seg, 16, 0);
	if (obj.type != CAPN_STRUCT || obj.data == NULL) {
		bad("struct16-alloc");
		capn_free(&c);
		return;
	}
	memset(obj.data, 0x5a, 16);
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || obj.data[0] != 0x5a)
		bad("struct16-install");
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || rd8(capn_root(&c).data) != ((2ull << 32) | 8) || obj.data[0] != 0)
		bad("struct16-self");
	capn_free(&c);
}

static void sibling_self(void)
{
	struct capn c;
	capn_ptr parent, a, b, el;
	int rc;

	capn_init_malloc(&c);
	parent = capn_new_struct(capn_root(&c).seg, 0, 2);
	a = capn_new_struct(parent.seg, 8, 0);
	b = capn_new_struct(parent.seg, 8, 0);
	if (parent.type != CAPN_STRUCT || a.data == NULL || b.data == NULL) {
		bad("sib-alloc");
		capn_free(&c);
		return;
	}
	memset(a.data, 0, 8);
	memset(b.data, 0, 8);
	a.data[0] = 0x5a;
	b.data[0] = 0x22;
	rc = capn_setp(parent, 0, a);
	if (rc != 0 || rd8(parent.data) != ((1ull << 32) | 4))
		bad("sib-install");
	rc = capn_setp(parent, 1, b);
	if (rc != 0)
		bad("sib-peer");
	el = capn_getp(parent, 0, 1);
	rc = capn_setp(parent, 0, el);
	if (rc != 0 || rd8(parent.data) != ((1ull << 32) | 0xc) || el.data[0] != 0)
		bad("sib-self");
	if (rd8(b.data) != 0x22)
		bad("ptr0-byte");
	capn_free(&c);
}

static void root_sibling(int datasz, uint64_t expect, const char *tag)
{
	struct capn c;
	capn_ptr obj, sib;
	int rc;

	capn_init_malloc(&c);
	obj = capn_new_struct(capn_root(&c).seg, datasz, 0);
	if (obj.data == NULL) {
		bad(tag);
		capn_free(&c);
		return;
	}
	memset(obj.data, 0, (size_t)datasz);
	obj.data[0] = 0x5a;
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0)
		bad(tag);
	sib = capn_new_struct(obj.seg, 8, 0);
	memset(sib.data, 0, 8);
	sib.data[0] = 0x22;
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || rd8(capn_root(&c).data) != expect || obj.data[0] != 0 || rd8(sib.data) != 0x22)
		bad(tag);
	capn_free(&c);
}

static void gap_self(int datasz, uint64_t expect, const char *tag)
{
	struct capn c;
	capn_ptr parent, gap, target, el;
	int rc;

	capn_init_malloc(&c);
	parent = capn_new_struct(capn_root(&c).seg, 0, 2);
	gap = capn_new_struct(parent.seg, 8, 0);
	target = capn_new_struct(parent.seg, datasz, 0);
	if (parent.type != CAPN_STRUCT || gap.data == NULL || target.data == NULL) {
		bad(tag);
		capn_free(&c);
		return;
	}
	gap.data[0] = 0x11;
	target.data[0] = 0x5a;
	rc = capn_setp(parent, 1, target);
	if (rc != 0)
		bad(tag);
	el = capn_getp(parent, 1, 1);
	rc = capn_setp(parent, 1, el);
	if (rc != 0 || rd8(parent.data + 8) != expect || el.data[0] != 0 || gap.data[0] != 0x11)
		bad(tag);
	capn_free(&c);
}

static void empty_self(void)
{
	struct capn c;
	capn_ptr obj;
	int rc;

	capn_init_malloc(&c);
	obj = capn_new_struct(capn_root(&c).seg, 0, 0);
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || rd8(capn_root(&c).data) != 0xfffffffcull)
		bad("empty-install");
	rc = capn_setp(capn_root(&c), 0, obj);
	if (rc != 0 || rd8(capn_root(&c).data) != 0xfffffffcull)
		bad("empty-self");
	{
		capn_ptr sib = capn_new_struct(capn_root(&c).seg, 8, 0);

		sib.data[0] = 0x22;
		rc = capn_setp(capn_root(&c), 0, obj);
		if (rc != 0 || rd8(capn_root(&c).data) != 0xfffffffcull || sib.data[0] != 0x22)
			bad("empty-sib");
	}
	capn_free(&c);
}

static void oneword_seg(void)
{
	struct capn c;
	struct capn_segment seg0;
	unsigned char rootbuf[8];
	capn_ptr root, big, obj;
	uint64_t before, after;
	int rc;

	capn_init_malloc(&c);
	memset(&seg0, 0, sizeof seg0);
	memset(rootbuf, 0, sizeof rootbuf);
	seg0.data = (char *)rootbuf;
	seg0.cap = sizeof rootbuf;
	seg0.len = 0;
	capn_append_segment(&c, &seg0);
	root = capn_root(&c);
	big = capn_new_struct(root.seg, 4000, 0);
	/* The next segment is larger than this struct. Fill it so the
	 * one-word object is still in a segment of its own. */
	if (big.seg && big.seg != root.seg)
		big.seg->len = big.seg->cap;
	obj = capn_new_struct(root.seg, 8, 0);
	if (big.type != CAPN_STRUCT || obj.type != CAPN_STRUCT || obj.data == NULL ||
	    obj.seg == root.seg || obj.seg == big.seg) {
		bad("oneword-alloc");
		capn_free(&c);
		return;
	}
	obj.data[0] = 0x5a;
	rc = capn_setp(root, 0, obj);
	before = rd8(root.data);
	if (rc != 0 || before != 0x0000000200000002ull || obj.data[0] != 0x5a)
		bad("oneword-install");
	rc = capn_setp(root, 0, obj);
	after = rd8(root.data);
	if (rc != 0 || after != 0x0000000200000012ull || obj.data[0] != 0)
		bad("oneword-self");
	capn_free(&c);
}

/* A 100-word far claim in an 816-byte segment clears offsets 16 through 815.
 * Offsets 16 through 31 are the first 16 body bytes.
 * Offsets 32 through 815 are 784 bytes. Offset 816 stays 0xCD. */
static void over_784(void)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[900];
	capn_ptr root, nil;
	int i, rc, n, head;

	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0xCD, sizeof buf);
	seg.data = (char *)buf;
	seg.cap = 816;
	seg.len = 816;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	put8(buf, 0x000000000000000aull);
	put8(buf + 8, 0x0000006400000000ull);
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = (char *)buf;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	rc = capn_setp(root, 0, nil);
	head = 1;
	for (i = 16; i < 32; i++) {
		if (buf[i] != 0)
			head = 0;
	}
	n = 0;
	for (i = 32; i < 816; i++) {
		if (buf[i] == 0)
			n++;
	}
	if (rc != 0 || head == 0 || n != 784 || buf[816] != 0xCD)
		bad("over-784");
}

static void far_self(void)
{
	struct capn c;
	capn_ptr big, obj;
	uint64_t before, after;
	int rc;

	capn_init_malloc(&c);
	big = capn_new_struct(capn_root(&c).seg, 4000, 0);
	obj = capn_new_struct(capn_root(&c).seg, 8, 0);
	if (big.type != CAPN_STRUCT || obj.type != CAPN_STRUCT || obj.seg == capn_root(&c).seg) {
		bad("far-alloc");
		capn_free(&c);
		return;
	}
	obj.data[0] = 0x5a;
	rc = capn_setp(capn_root(&c), 0, obj);
	before = rd8(capn_root(&c).data);
	if (rc != 0 || (before & 7) != 2 || obj.data[0] != 0x5a)
		bad("far-install");
	rc = capn_setp(capn_root(&c), 0, obj);
	after = rd8(capn_root(&c).data);
	if (rc != 0 || after == before || (after & 7) != 2 || obj.data[0] != 0)
		bad("far-self");
	if (after != 0x0000000100000012ull)
		bad("far-word");
	capn_free(&c);
}

static void far_room(void)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[256];
	capn_ptr root, obj;
	uint64_t before, after;
	int rc;

	capn_init_malloc(&c);
	root = capn_root(&c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0, sizeof buf);
	seg.data = (char *)buf;
	seg.cap = sizeof buf;
	seg.len = 0;
	capn_append_segment(&c, &seg);
	obj = capn_new_struct(&seg, 8, 0);
	if (obj.data == NULL || obj.seg == root.seg) {
		bad("far-room-alloc");
		capn_free(&c);
		return;
	}
	obj.data[0] = 0x5a;
	rc = capn_setp(root, 0, obj);
	before = rd8(root.data);
	if (rc != 0 || before != 0x000000010000000aull)
		bad("far-room-far");
	rc = capn_setp(root, 0, obj);
	after = rd8(root.data);
	if (rc != 0 || after != 0x0000000100000000ull || obj.data[0] != 0)
		bad("far-room-near");
	capn_free(&c);
}

static void far_overrun(void)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[32];
	capn_ptr root, nil;
	int i, rc;

	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0xAB, sizeof buf);
	seg.data = (char *)buf;
	seg.cap = sizeof buf;
	seg.len = sizeof buf;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	put8(buf, 0x000000000000000aull);
	put8(buf + 8, 0x0000006400000000ull);
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = (char *)buf;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	rc = capn_setp(root, 0, nil);
	/* On a guard page, C++ 1.4.0 raises SIGSEGV, and the words it
	 * clears first depend on the memset in use. A mapped tail
	 * is cleared. The library returns -1.
	 */
	if (rc != -1)
		bad("far-over-rc");
	if (rd8(buf) != 0x000000000000000aull ||
	    rd8(buf + 8) != 0x0000006400000000ull)
		bad("far-over-pad");
	/* Body bytes that stay are the C result. */
	for (i = 16; i < 32; i++) {
		if (buf[i] != 0xAB)
			bad("far-over-body");
	}
}

static void far_fit(void)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[32];
	capn_ptr root, nil;
	int i, rc;

	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0xAB, sizeof buf);
	seg.data = (char *)buf;
	seg.cap = sizeof buf;
	seg.len = sizeof buf;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	put8(buf, 0x000000000000000aull);
	put8(buf + 8, 0x0000000100000000ull);
	buf[16] = 0x11;
	buf[24] = 0x22;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = (char *)buf;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	rc = capn_setp(root, 0, nil);
	if (rc != 0 || rd8(buf) != 0 || rd8(buf + 8) != 0)
		bad("far-fit-pad");
	for (i = 16; i < 24; i++) {
		if (buf[i] != 0)
			bad("far-fit-body");
	}
	if (buf[24] != 0x22)
		bad("far-fit-neighbor");
	for (i = 25; i < 32; i++) {
		if (buf[i] != 0xAB)
			bad("far-fit-tail");
	}
}

/* A far pointer at word 0 lands on word 1, a struct of `claim` data
 * words in a 4-word segment. C++ 1.6.1 clear() of a 2-word claim zeros
 * words 0 through 3 and returns. A 3-word claim zeros the same words,
 * then writes word e+0 past the segment or faults on an unmapped page.
 * The library clears the 2-word claim and refuses the 3-word claim. */
static void far_claim_edge(uint64_t claim, int want_rc, const char *name)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[40];
	unsigned char snap[40];
	capn_ptr root, nil;
	int i, rc;

	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0xAB, sizeof buf);
	seg.data = (char *)buf;
	seg.cap = 32;
	seg.len = 32;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	put8(buf, 0x000000000000000aull);
	put8(buf + 8, claim << 32);
	memcpy(snap, buf, sizeof buf);
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = (char *)buf;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	rc = capn_setp(root, 0, nil);
	if (rc != want_rc)
		bad(name);
	for (i = 0; i < 32; i++) {
		if (buf[i] != (want_rc == 0 ? 0 : snap[i]))
			bad(name);
	}
	for (i = 32; i < 40; i++) {
		if (buf[i] != 0xAB)
			bad(name);
	}
}

static void list_self(void)
{
	struct capn c;
	capn_ptr list, el;
	int rc;
	unsigned char expect[8];

	capn_init_malloc(&c);
	list = capn_new_struct_list(capn_root(&c).seg, 1, 8, 0);
	if (list.type != CAPN_LIST || list.data == NULL) {
		bad("list-alloc");
		capn_free(&c);
		return;
	}
	memset(list.data, 0x44, 8);
	el = capn_getp(list, 0, 0);
	rc = capn_setp(list, 0, el);
	memset(expect, 0x44, 8);
	if (rc != 0 || memcmp(el.data, expect, 8) != 0)
		bad("list-self");
	el.data[0] = 0x5a;
	rc = capn_setp(list, 0, el);
	if (rc != 0 || el.data[0] != 0x5a)
		bad("list-5a");
	capn_free(&c);

	capn_init_malloc(&c);
	list = capn_new_struct_list(capn_root(&c).seg, 1, 8, 1);
	el = capn_getp(list, 0, 0);
	if (el.type != CAPN_STRUCT || el.data == NULL) {
		bad("comp-child-alloc");
		capn_free(&c);
		return;
	}
	el.data[0] = 0x44;
	{
		capn_ptr child = capn_new_struct(list.seg, 8, 0);
		capn_ptr back;

		child.data[0] = 0x11;
		rc = capn_setp(el, 0, child);
		if (rc != 0)
			bad("comp-child-set");
		rc = capn_setp(list, 0, el);
		back = capn_getp(el, 0, 1);
		if (rc != 0 || el.data[0] != 0x44 || back.data == NULL || back.data[0] != 0x11)
			bad("comp-child");
	}
	capn_free(&c);
}

static void text_self(void)
{
	struct capn c;
	capn_ptr list, el;
	capn_text t, got;

	capn_init_malloc(&c);
	list = capn_new_ptr_list(capn_root(&c).seg, 1);
	memset(&t, 0, sizeof t);
	t.str = "hi";
	t.len = 2;
	if (capn_set_text(list, 0, t) != 0)
		bad("text-set");
	el = capn_getp(list, 0, 1);
	if (capn_setp(list, 0, el) != 0)
		bad("text-self");
	memset(&got, 0, sizeof got);
	got = capn_get_text(list, 0, got);
	if (got.len != 2 || got.str == NULL || got.str[0] != 0)
		bad("text-zero");
	capn_free(&c);
}

static void data_self(void)
{
	struct capn c;
	capn_ptr list;
	capn_data d, got;

	capn_init_malloc(&c);
	list = capn_new_ptr_list(capn_root(&c).seg, 1);
	memset(&d, 0, sizeof d);
	d.p = capn_new_list(list.seg, 1, 1, 0);
	d.p.data[0] = 0x5a;
	if (capn_set_data(list, 0, d) != 0)
		bad("data-set");
	got = capn_get_data(list, 0);
	if (got.p.data == NULL || got.p.data[0] != 0x5a)
		bad("data-before");
	if (capn_set_data(list, 0, got) != 0)
		bad("data-self");
	got = capn_get_data(list, 0);
	if (got.p.data == NULL || got.p.data[0] != 0)
		bad("data-zero");
	capn_free(&c);
}

static void ptr_list_self(void)
{
	struct capn c;
	capn_ptr list, st, el;

	capn_init_malloc(&c);
	list = capn_new_ptr_list(capn_root(&c).seg, 1);
	st = capn_new_struct(list.seg, 8, 0);
	st.data[0] = 0x11;
	if (capn_setp(list, 0, st) != 0)
		bad("ptr-set");
	el = capn_getp(list, 0, 1);
	if (el.data == NULL || el.data[0] != 0x11)
		bad("ptr-before");
	if (capn_setp(list, 0, el) != 0 || el.data[0] != 0)
		bad("ptr-zero");
	capn_free(&c);
}

static int grab_frame(void *ctx, const uint8_t *data, size_t len)
{
	uint8_t *buf = ctx;

	if (len > 8192)
		return -1;
	memcpy(buf, data, len);
	memcpy(buf + 8192, &len, sizeof len);
	return 0;
}

static void provide70(void)
{
	struct capn_rpc_conn conn;
	uint8_t buf[8192 + sizeof(size_t)];
	char host[71];
	size_t len;
	uint32_t qid;
	size_t i, hits;

	memset(&conn, 0, sizeof conn);
	memset(buf, 0, sizeof buf);
	capn_rpc_init(&conn, grab_frame, buf);
	memset(host, 'H', 70);
	host[70] = 0;
	qid = capn_rpc_send_provide(&conn, 0, host, 1, 0);
	memcpy(&len, buf + 8192, sizeof len);
	hits = 0;
	for (i = 0; i + 70 <= len && i + 70 <= 8192; i++) {
		if (memcmp(buf + i, host, 70) == 0)
			hits++;
	}
	if (qid != 0 || hits != 1)
		bad("provide70");
	capn_rpc_free(&conn);
}

static void sections(void)
{
	struct capn c;
	capn_ptr wide, data_over, ptr_over;

	capn_init_malloc(&c);
	wide = capn_new_struct(capn_root(&c).seg, 40000 * 8, 30000);
	if (wide.type != CAPN_STRUCT || wide.datasz != 40000u * 8u || wide.ptrs != 30000u)
		bad("sum-70000");
	data_over = capn_new_struct(capn_root(&c).seg, 65536 * 8, 0);
	ptr_over = capn_new_struct(capn_root(&c).seg, 0, 65536);
	if (data_over.type != CAPN_NULL || ptr_over.type != CAPN_NULL)
		bad("section-65536");
	capn_free(&c);
}

static int send_ok(void *ctx, const uint8_t *data, size_t len)
{
	(void) ctx;
	(void) data;
	(void) len;
	return 0;
}

static void null_data_list(void)
{
	struct capn c;
	capn_ptr obj, sib;
	capn_data d, got;
	capn_list8 real, fresh;
	int rc, i;

	capn_init_malloc(&c);
	obj = capn_new_struct(capn_root(&c).seg, 0, 1);
	sib = capn_new_struct(obj.seg, 8, 0);
	memset(sib.data, 0x11, 8);
	memset(&d, 0, sizeof d);
	d.p.type = CAPN_LIST;
	d.p.datasz = 1;
	d.p.len = 4;
	d.p.seg = obj.seg;
	rc = capn_set_data(obj, 0, d);
	got = capn_get_data(obj, 0);
	if (rc != 0 || sib.data != obj.data + 8 || rd8(obj.data) != 0x0000002200000001ull)
		bad("null-data-word");
	if (got.p.type != CAPN_LIST || got.p.len != 4 || got.p.data == NULL) {
		bad("null-data-alias");
	} else {
		for (i = 0; i < 4; i++) {
			if ((unsigned char) got.p.data[i] != 0x11)
				bad("null-data-alias");
		}
	}
	real = capn_new_list8(obj.seg, 4);
	memset(real.p.data, 0x5a, 4);
	d.p = real.p;
	rc = capn_set_data(obj, 0, d);
	memset(&d, 0, sizeof d);
	d.p.type = CAPN_LIST;
	d.p.datasz = 1;
	d.p.len = 4;
	d.p.seg = obj.seg;
	rc |= capn_set_data(obj, 0, d);
	if (rc != 0 || rd8(obj.data) != 0)
		bad("null-data-replace");
	obj = capn_new_struct(capn_root(&c).seg, 0, 1);
	fresh = capn_new_list8(obj.seg, 4);
	fresh.p.data[0] = 0x5a;
	d.p = fresh.p;
	rc = capn_set_data(obj, 0, d);
	got = capn_get_data(obj, 0);
	if (rc != 0 || got.p.data != fresh.p.data)
		bad("data-adopt");
	fresh.p.data[0] = 0x99;
	got = capn_get_data(obj, 0);
	if (got.p.data == NULL || (unsigned char) got.p.data[0] != 0x99)
		bad("data-adopt");
	real = capn_new_list8(obj.seg, 4);
	real.p.data[0] = 0x5a;
	d.p = real.p;
	rc = capn_set_data(obj, 0, d);
	got = capn_get_data(obj, 0);
	if (rc != 0 || got.p.data == real.p.data)
		bad("data-copy");
	capn_free(&c);
}

static void text_seg(void)
{
	struct capn c;
	capn_ptr obj, built, other;
	capn_text t, def, got;
	int rc;

	capn_init_malloc(&c);
	obj = capn_new_struct(capn_root(&c).seg, 0, 1);
	memset(&t, 0, sizeof t);
	t.len = 2;
	t.seg = obj.seg;
	memset(&def, 0, sizeof def);
	def.str = "DEF";
	def.len = 3;
	rc = capn_set_text(obj, 0, t);
	if (rc != 0 || rd8(obj.data) != 0x0000001a00000001ull)
		bad("null-str-seg");
	built = capn_new_string(obj.seg, "hi", 2);
	memset(&t, 0, sizeof t);
	t.str = built.data;
	t.len = 2;
	t.seg = built.seg;
	rc = capn_set_text(obj, 0, t);
	memset(&t, 0, sizeof t);
	t.len = 2;
	t.seg = obj.seg;
	rc |= capn_set_text(obj, 0, t);
	if (rc != 0 || rd8(obj.data) != 0)
		bad("null-str-replace");
	obj = capn_new_struct(capn_root(&c).seg, 0, 1);
	built = capn_new_string(obj.seg, "hi", 2);
	memset(&t, 0, sizeof t);
	t.str = built.data;
	t.len = 2;
	t.seg = built.seg;
	rc = capn_set_text(obj, 0, t);
	got = capn_get_text(obj, 0, def);
	if (rc != 0 || got.str != built.data)
		bad("text-adopt");
	built.data[0] = 'Z';
	got = capn_get_text(obj, 0, def);
	if (got.str != built.data || got.str[0] != 'Z')
		bad("text-adopt-mut");
	other = capn_new_string(obj.seg, "yo", 2);
	t.str = other.data;
	t.len = 2;
	t.seg = other.seg;
	rc = capn_set_text(obj, 0, t);
	got = capn_get_text(obj, 0, def);
	if (rc != 0 || got.str == other.data)
		bad("text-copy");
	capn_free(&c);
}

static void dyn_nonscalar(void)
{
	struct capn_dyn_field f;
	capn_ptr st;
	int rc;

	memset(&f, 0, sizeof f);
	f.type.kind = CAPN_DYN_TEXT;
	memset(&st, 0, sizeof st);
	rc = capn_dyn_set_bits(st, &f, 1);
	if (rc != 0)
		bad("dyn-nonscalar");
}

static void provide_null(void)
{
	struct capn_rpc_conn conn;
	uint32_t qid;

	memset(&conn, 0, sizeof conn);
	capn_rpc_init(&conn, send_ok, NULL);
	qid = capn_rpc_send_provide(&conn, 0, NULL, 1, 0);
	if (qid != (uint32_t) -1)
		bad("provide-null");
	capn_rpc_free(&conn);
}

static void write_fd_null(void)
{
	pid_t pid;
	int st;

	pid = fork();
	if (pid < 0) {
		bad("write-fd-fork");
		return;
	}
	if (pid == 0) {
		struct capn c;

		capn_init_malloc(&c);
		(void) capn_root(&c);
		(void) capn_write_fd(&c, NULL, -1, 0);
		_exit(0);
	}
	if (waitpid(pid, &st, 0) < 0) {
		bad("write-fd-wait");
		return;
	}
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
		bad("write-fd-null");
}

/* On a guard page, 1.4.0 raises signal 11, and the words it clears
 * first depend on the memset in use. A mapped tail is cleared.
 * The library returns -1 and leaves the bytes.
 */
static void cpp14_throw_image(void)
{
	struct capn c;
	struct capn_segment seg;
	unsigned char buf[64], snap[64];
	capn_ptr root, nil;
	int rc;

	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	memset(buf, 0xAB, 64);
	seg.data = (char *)buf;
	seg.cap = 64;
	seg.len = 64;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	put8(buf, 100ull << 32);
	memcpy(snap, buf, 64);
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = (char *)buf;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	rc = capn_setp(root, 0, nil);
	if (rc != -1 || memcmp(buf, snap, 64))
		bad("overrun-image");

	memset(buf, 0xAB, 32);
	seg.cap = 32;
	seg.len = 32;
	put8(buf, 0x000000000000000aull);
	put8(buf + 8, 0x0000006400000000ull);
	memcpy(snap, buf, 32);
	root.data = (char *)buf;
	rc = capn_setp(root, 0, nil);
	if (rc != -1 || memcmp(buf, snap, 32))
		bad("far-over-image");
}

int main(void)
{
	overrun();
	far_overrun();
	cpp14_throw_image();
	far_fit();
	far_claim_edge(2, 0, "far-claim-fits-end");
	far_claim_edge(3, -1, "far-claim-one-past");
	struct_self();
	root_sibling(8, (1ull << 32) | 8, "sib8");
	root_sibling(16, (2ull << 32) | 0xc, "sib16");
	sibling_self();
	gap_self(8, (1ull << 32) | 8, "gap8");
	gap_self(16, (2ull << 32) | 0xc, "gap16");
	empty_self();
	far_self();
	oneword_seg();
	over_784();
	far_room();
	list_self();
	text_self();
	data_self();
	ptr_list_self();
	sections();
	if (capn_flip8(0xab) != 0xab)
		bad("flip8");
	provide70();
	null_data_list();
	text_seg();
	dyn_nonscalar();
	provide_null();
	write_fd_null();
	if (CAPN_RPC_MAX_ECHOES != 8)
		bad("echoes");
	return fails ? 1 : 0;
}
