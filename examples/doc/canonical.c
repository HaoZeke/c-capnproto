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
	fprintf(stderr, "canonical: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c, canon, rc;
	struct Person p, out;
	Person_ptr pp, rp;
	uint8_t buf[4096], flat[4096];
	int64_t sz, fz;

	capn_init_malloc(&c);
	memset(&p, 0, sizeof p);
	p.id = 17;
	p.name = txt("Firstname Lastname");
	pp = new_Person(capn_root(&c).seg);
	write_Person(&p, pp);
	if (capn_set_root(&c, pp.p) != 0) {
		capn_free(&c);
		return fail("set root");
	}

	capn_init_malloc(&canon);
	if (capn_canonicalize(&c, &canon) != 0 || !capn_is_canonical(&canon)) {
		capn_free(&c);
		capn_free(&canon);
		return fail("canonicalize");
	}
	capn_free(&c);

	sz = capn_write_mem(&canon, buf, sizeof buf, 0);
	fz = capn_write_flat(&canon, flat, sizeof flat);
	if (sz < 0 || fz < 0) {
		capn_free(&canon);
		return fail("write");
	}
	capn_free(&canon);

	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("read");
	rp.p = capn_getp(capn_root(&rc), 0, 1);
	memset(&out, 0, sizeof out);
	read_Person(&out, rp);
	if (!capn_ok(&rc) || out.id != 17) {
		capn_free(&rc);
		return fail("value");
	}
	printf("canonical=%lld flat=%lld id=%u\n",
	       (long long)sz, (long long)fz, (unsigned)out.id);
	capn_free(&rc);
	return 0;
}
