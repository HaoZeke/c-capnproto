#include <stdio.h>

#include "capnp_c.h"

static int fail(const char *msg)
{
	fprintf(stderr, "multiseg: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c, rc;
	capn_list8 list, got;
	uint8_t buf[16384];
	int64_t sz;
	int i;

	capn_init_malloc(&c);
	list = capn_new_list8(capn_root(&c).seg, 8000);
	if (list.p.type == CAPN_NULL || c.segnum < 2) {
		capn_free(&c);
		return fail("segments");
	}
	if (capn_set8(list, 0, 0x5a) != 0 || capn_set8(list, 7999, 0xa5) != 0) {
		capn_free(&c);
		return fail("set");
	}
	if (capn_set_root(&c, list.p) != 0) {
		capn_free(&c);
		return fail("root");
	}
	sz = capn_write_mem(&c, buf, sizeof buf, 0);
	if (sz < 0 || c.segnum < 2) {
		capn_free(&c);
		return fail("write");
	}
	printf("segments=%u bytes=%lld\n", c.segnum, (long long)sz);
	capn_free(&c);

	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("read");
	got.p = capn_getp(capn_root(&rc), 0, 1);
	if (!capn_ok(&rc) || capn_len(got) != 8000 ||
	    capn_get8(got, 0) != 0x5a || capn_get8(got, 7999) != 0xa5) {
		capn_free(&rc);
		return fail("value");
	}
	for (i = 1; i < 7999; i++) {
		if (capn_get8(got, i) != 0) {
			capn_free(&rc);
			return fail("zero");
		}
	}
	capn_free(&rc);
	return 0;
}
