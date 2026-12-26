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
	fprintf(stderr, "quickstart: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c;
	struct capn_segment *cs;
	struct Person p;
	struct Person_PhoneNumber pn0, pn1;
	Person_ptr pp;
	uint8_t buf[4096];
	int64_t sz;
	struct capn rc;
	Person_ptr rp;
	struct Person out;
	struct Person_PhoneNumber r0;

	capn_init_malloc(&c);
	cs = capn_root(&c).seg;

	memset(&p, 0, sizeof p);
	p.id = 17;
	p.name = txt("Firstname Lastname");
	p.email = txt("username@domain.com");
	p.employment_which = Person_employment_school;
	p.employment.school = txt("of life");
	p.phones = new_Person_PhoneNumber_list(cs, 2);

	memset(&pn0, 0, sizeof pn0);
	pn0.number = txt("123");
	pn0.type = Person_PhoneNumber_Type_work;
	set_Person_PhoneNumber(&pn0, p.phones, 0);

	memset(&pn1, 0, sizeof pn1);
	pn1.number = txt("234");
	pn1.type = Person_PhoneNumber_Type_home;
	set_Person_PhoneNumber(&pn1, p.phones, 1);

	pp = new_Person(cs);
	write_Person(&p, pp);
	if (capn_set_root(&c, pp.p) != 0) {
		capn_free(&c);
		return fail("set root");
	}
	sz = capn_write_mem(&c, buf, sizeof buf, 0);
	capn_free(&c);
	if (sz < 0)
		return fail("write");

	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("read");
	/* read_Person does not validate. capn_validate is opt-in. */
	if (capn_validate(&rc) != 0) {
		capn_free(&rc);
		return fail("validate");
	}
	rp.p = capn_getp(capn_root(&rc), 0, 1);
	memset(&out, 0, sizeof out);
	read_Person(&out, rp);
	if (!capn_ok(&rc)) {
		capn_free(&rc);
		return fail("decode");
	}
	if (out.id != 17 || out.name.len != 18 ||
	    strcmp(out.name.str, "Firstname Lastname") != 0) {
		capn_free(&rc);
		return fail("name");
	}
	if (!Person_has_name(rp) || !Person_has_phones(rp)) {
		capn_free(&rc);
		return fail("has");
	}
	if (out.employment_which != Person_employment_school ||
	    strcmp(out.employment.school.str, "of life") != 0) {
		capn_free(&rc);
		return fail("union");
	}
	if (capn_len(out.phones) != 2) {
		capn_free(&rc);
		return fail("phones");
	}
	memset(&r0, 0, sizeof r0);
	get_Person_PhoneNumber(&r0, out.phones, 0);
	if (r0.type != Person_PhoneNumber_Type_work ||
	    strcmp(r0.number.str, "123") != 0) {
		capn_free(&rc);
		return fail("phone");
	}
	printf("id=%u name=%s phones=%d school=%s\n",
	       (unsigned)out.id, out.name.str, capn_len(out.phones),
	       out.employment.school.str);
	capn_free(&rc);
	return 0;
}
