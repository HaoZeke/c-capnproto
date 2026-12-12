#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "capnp_c.h"
#include "capn-dyn.h"
#include "note.capnp.h"

static int fail(const char *msg)
{
	fprintf(stderr, "reflect: %s\n", msg);
	return 1;
}

int main(void)
{
	struct capn c, c2;
	struct capn_segment *seg;
	struct capn_dyn_error err;
	const struct capn_dyn_field *id;
	capn_ptr st, st2;
	struct Note n, n2;
	Note_ptr np, np2;
	char *text, *json;
	const char *spec = "(id = 7, body = \"hi\")";

	memset(&err, 0, sizeof err);
	capn_init_malloc(&c);
	seg = capn_root(&c).seg;
	if (capn_dyn_from_text(&Note_dyn, spec, strlen(spec), seg, &st, &err) != 0) {
		fprintf(stderr, "reflect: %s\n", err.message);
		capn_free(&c);
		return 1;
	}
	if (capn_set_root(&c, st) != 0) {
		capn_free(&c);
		return fail("root");
	}
	np.p = st;
	memset(&n, 0, sizeof n);
	read_Note(&n, np);
	id = capn_dyn_find_field(&Note_dyn, "id");
	text = capn_dyn_to_text(&Note_dyn, st);
	json = capn_dyn_to_json(&Note_dyn, st, CAPN_DYN_COMPACT);
	if (!capn_ok(&c) || n.id != 7 || id == NULL ||
	    capn_dyn_get_bits(st, id) != 7 || text == NULL || json == NULL ||
	    n.body.str == NULL || strcmp(n.body.str, "hi") != 0) {
		free(text);
		free(json);
		capn_free(&c);
		return fail("text");
	}

	capn_init_malloc(&c2);
	if (capn_dyn_from_json(&Note_dyn, json, strlen(json),
			       capn_root(&c2).seg, &st2, &err) != 0) {
		fprintf(stderr, "reflect: %s\n", err.message);
		free(text);
		free(json);
		capn_free(&c);
		capn_free(&c2);
		return 1;
	}
	np2.p = st2;
	memset(&n2, 0, sizeof n2);
	read_Note(&n2, np2);
	if (n2.id != 7 || n2.body.str == NULL || strcmp(n2.body.str, "hi") != 0) {
		free(text);
		free(json);
		capn_free(&c);
		capn_free(&c2);
		return fail("json");
	}
	printf("text=%s\njson=%s\n", text, json);
	free(text);
	free(json);
	capn_free(&c);
	capn_free(&c2);
	return 0;
}
