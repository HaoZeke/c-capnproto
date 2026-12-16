#include <stdio.h>
#include <string.h>

#include "capnp_c.h"

static int fail(const char *msg)
{
	fprintf(stderr, "empty: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c;
	capn_ptr e;
	static const uint8_t wire[8] = {
		0xfc, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00
	};

	capn_init_malloc(&c);
	e = capn_new_struct(capn_root(&c).seg, 0, 0);
	if (e.type != CAPN_STRUCT || e.data == NULL) {
		capn_free(&c);
		return fail("new");
	}
	if (capn_set_root(&c, e) != 0) {
		capn_free(&c);
		return fail("root");
	}
	if (memcmp(c.seglist->data, wire, 8) != 0) {
		capn_free(&c);
		return fail("word");
	}
	printf("empty-struct=0xFFFFFFFC\n");
	capn_free(&c);
	return 0;
}
