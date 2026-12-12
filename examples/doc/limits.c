#include <stdio.h>
#include <string.h>

#include "capnp_c.h"
#include "addressbook.capnp.h"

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
	fprintf(stderr, "limits: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c, rc;
	struct Person p, out;
	Person_ptr pp, rp;
	uint8_t buf[4096];
	int64_t sz;

	capn_init_malloc(&c);
	memset(&p, 0, sizeof p);
	p.id = 17;
	p.name = txt("Firstname Lastname");
	pp = new_Person(capn_root(&c).seg);
	write_Person(&p, pp);
	if (capn_set_root(&c, pp.p) != 0) {
		capn_free(&c);
		return fail("root");
	}
	sz = capn_write_mem(&c, buf, sizeof buf, 0);
	capn_free(&c);
	if (sz < 0)
		return fail("write");

	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("init");
	rc.traversal_limit = 1;
	rp.p = capn_getp(capn_root(&rc), 0, 1);
	memset(&out, 0, sizeof out);
	read_Person(&out, rp);
	if (capn_ok(&rc) || capn_validate(&rc) == 0) {
		capn_free(&rc);
		return fail("budget");
	}
	printf("traversal-limit=1 capn_ok=0\n");
	capn_free(&rc);

	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("init2");
	rc.nesting_limit = 1;
	rp.p = capn_getp(capn_root(&rc), 0, 1);
	read_Person(&out, rp);
	if (capn_ok(&rc)) {
		capn_free(&rc);
		return fail("nesting");
	}
	printf("nesting-limit=1 capn_ok=0\n");
	capn_free(&rc);
	return 0;
}
