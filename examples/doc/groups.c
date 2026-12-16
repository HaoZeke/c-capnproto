#include <stdio.h>
#include <string.h>

#include "capnp_c.h"
#include "test.capnp.h"

static capn_text txt(const char *s)
{
	capn_text t;

	t.len = (int)strlen(s);
	t.str = s;
	t.seg = NULL;
	return t;
}

static int fail(const char *msg)
{
	fprintf(stderr, "groups: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c, rc;
	struct TestGroups g, out;
	TestGroups_ptr gp, rp;
	uint8_t buf[4096];
	int64_t sz;

	capn_init_malloc(&c);
	memset(&g, 0, sizeof g);
	g.groups_which = TestGroups_groups_foo;
	g.groups.foo.corge = 4;
	g.groups.foo.grault = 9;
	g.groups.foo.garply = txt("plugh");
	gp = new_TestGroups(capn_root(&c).seg);
	write_TestGroups(&g, gp);
	if (capn_set_root(&c, gp.p) != 0) {
		capn_free(&c);
		return fail("root");
	}
	sz = capn_write_mem(&c, buf, sizeof buf, 0);
	capn_free(&c);
	if (sz < 0)
		return fail("write");

	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("read");
	rp.p = capn_getp(capn_root(&rc), 0, 1);
	memset(&out, 0, sizeof out);
	read_TestGroups(&out, rp);
	if (!capn_ok(&rc) || out.groups_which != TestGroups_groups_foo ||
	    out.groups.foo.corge != 4 || out.groups.foo.grault != 9 ||
	    strcmp(out.groups.foo.garply.str, "plugh") != 0) {
		capn_free(&rc);
		return fail("value");
	}
	printf("group=foo corge=%d grault=%lld\n",
	       out.groups.foo.corge, (long long)out.groups.foo.grault);
	capn_free(&rc);
	return 0;
}
