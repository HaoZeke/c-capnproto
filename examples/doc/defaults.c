#include <stdio.h>
#include <string.h>

#include "capnp_c.h"
#include "codegen-defaults.capnp.h"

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
	fprintf(stderr, "defaults: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c, rc;
	struct Greeting g;
	struct Event ev, er;
	Greeting_ptr gp, rp;
	Event_ptr ep, erp;
	capn_text hello, plain, arg;
	char hello_copy[8];
	uint8_t buf[4096];
	int64_t sz;

	if (answer != 42)
		return fail("const");

	capn_init_malloc(&c);
	memset(&g, 0, sizeof g);
	gp = new_Greeting(capn_root(&c).seg);
	write_Greeting(&g, gp);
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
	hello = Greeting_get_hello(rp);
	plain = Greeting_get_plain(rp);
	if (!capn_ok(&rc) || Greeting_has_hello(rp) != 0 ||
	    hello.len != 2 || strcmp(hello.str, "hi") != 0 ||
	    Greeting_has_plain(rp) != 0 || plain.len != 0) {
		capn_free(&rc);
		return fail("greeting");
	}
	memcpy(hello_copy, hello.str, 3);
	capn_free(&rc);

	capn_init_malloc(&c);
	memset(&ev, 0, sizeof ev);
	ev.args.p = capn_new_ptr_list(capn_root(&c).seg, 2);
	if (capn_set_text(ev.args.p, 0, txt("alpha")) != 0 ||
	    capn_set_text(ev.args.p, 1, txt("beta")) != 0) {
		capn_free(&c);
		return fail("list text 2");
	}
	ep = new_Event(capn_root(&c).seg);
	write_Event(&ev, ep);
	if (capn_set_root(&c, ep.p) != 0) {
		capn_free(&c);
		return fail("event root");
	}
	sz = capn_write_mem(&c, buf, sizeof buf, 0);
	capn_free(&c);
	if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
		return fail("event read");
	erp.p = capn_getp(capn_root(&rc), 0, 1);
	memset(&er, 0, sizeof er);
	read_Event(&er, erp);
	arg = capn_get_text(er.args.p, 1, txt(""));
	if (!capn_ok(&rc) || capn_len(er.args) != 2 ||
	    arg.len != 4 || strcmp(arg.str, "beta") != 0) {
		capn_free(&rc);
		return fail("event");
	}
	printf("default-hello=%s list=%d const=%d\n",
	       hello_copy, capn_len(er.args), answer);
	capn_free(&rc);
	return 0;
}
