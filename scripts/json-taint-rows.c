/* One flatten row, on the descriptors this file was compiled with.
 * argv is the schema name and the variant.
 * A row still running after the wait prints (hang).
 * cc -O2 -std=c99 -I lib -I <gen> scripts/json-taint-rows.c <gen>/json-taint-src.capnp.c -lcapnp_c
 */
#define _POSIX_C_SOURCE 200809L
#include "json-taint-src.capnp.h"

#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static sigjmp_buf jb;

static void onalarm(int sig)
{
	(void) sig;
	siglongjmp(jb, 1);
}

static const struct capn_dyn_field *F(const struct capn_dyn_struct *s, const char *n)
{
	int i;

	for (i = 0; i < s->nfields; i++) {
		if (s->fields[i].name != NULL && strcmp(s->fields[i].name, n) == 0)
			return &s->fields[i];
	}
	fprintf(stderr, "missing %s.%s\n", s->name != NULL ? s->name : "?", n);
	exit(2);
}

static capn_ptr alloc_s(struct capn *c, const struct capn_dyn_struct *s)
{
	capn_ptr p;

	p = capn_new_struct(capn_root(c).seg, (int) s->data_words * 8, s->pointers);
	if (p.type == CAPN_NULL)
		exit(2);
	return p;
}

static void setk(capn_ptr st, const struct capn_dyn_field *f, uint64_t v)
{
	if (capn_dyn_set_bits(st, f, v) != 0)
		exit(2);
}

static void setp(capn_ptr st, const struct capn_dyn_field *f, capn_ptr child)
{
	if (capn_setp(st, (int) f->offset, child) != 0)
		exit(2);
}

static void show(const char *schema, const char *variant,
                 const struct capn_dyn_struct *s, capn_ptr root)
{
	struct capn *c = root.seg->capn;
	int compact;

	for (compact = 1; compact >= 0; compact--) {
		char *doc = NULL;
		const char *form = compact ? "compact" : "spaced";

		c->decode_err = 0;
		c->traversal_used = 0;
		if (sigsetjmp(jb, 1) != 0) {
			printf("%s\t%s\t%s\t%d\t%zu\t(hang)\n", schema, variant, form,
			       c->decode_err, c->traversal_used);
			fflush(stdout);
			continue;
		}
		alarm(1);
		doc = capn_dyn_to_json(s, root, compact ? CAPN_DYN_COMPACT : 0);
		alarm(0);
		printf("%s\t%s\t%s\t%d\t%zu\t%s\n", schema, variant, form,
		       c->decode_err, c->traversal_used,
		       doc != NULL ? doc : "(none)");
		fflush(stdout);
		free(doc);
	}
}

static void bits(void)
{
	struct row {
		const char *schema;
		const char *field;
		const struct capn_dyn_struct *s;
	};
	const struct row rows[] = {
		{"Node", "child", &Node_dyn},
		{"CycleA", "fwd", &CycleA_dyn},
		{"CycleB", "back", &CycleB_dyn},
		{"TaintIn", "c", &TaintIn_dyn},
		{"TaintInR", "c", &TaintInR_dyn},
		{"TaintInLoop", "back", &TaintInLoop_dyn},
		{"TaintInLoopR", "back", &TaintInLoopR_dyn},
		{"TaintInBack", "fwd", &TaintInBack_dyn},
		{"TaintInBackR", "fwd", &TaintInBackR_dyn},
		{"TaintReach", "x", &TaintReach_dyn},
		{"TaintReachR", "x", &TaintReachR_dyn},
		{"TaintReachMid", "c", &TaintReachMid_dyn},
		{"TaintReachMidR", "c", &TaintReachMidR_dyn},
		{"TaintReachA", "b", &TaintReachA_dyn},
		{"TaintReachAR", "b", &TaintReachAR_dyn},
		{"TaintReachB", "a", &TaintReachB_dyn},
		{"TaintReachBR", "a", &TaintReachBR_dyn},
		{"FlatText", "t", &FlatText_dyn},
	};
	size_t i;

	for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
		const struct capn_dyn_field *f = F(rows[i].s, rows[i].field);

		printf("bit\t%s\t%s\t%d\n", rows[i].schema, rows[i].field, f->json_flatten);
	}
}

static void node_null(void)
{
	struct capn c;
	capn_ptr st;

	capn_init_malloc(&c);
	st = alloc_s(&c, &Node_dyn);
	setk(st, F(&Node_dyn, "k"), 1);
	show("Node", "null", &Node_dyn, st);
	capn_free(&c);
}

static void node_child(void)
{
	struct capn c;
	capn_ptr st, kid;

	capn_init_malloc(&c);
	st = alloc_s(&c, &Node_dyn);
	kid = alloc_s(&c, &Node_dyn);
	setk(st, F(&Node_dyn, "k"), 1);
	setk(kid, F(&Node_dyn, "k"), 2);
	setp(st, F(&Node_dyn, "child"), kid);
	show("Node", "child", &Node_dyn, st);
	capn_free(&c);
}

static void node_d3(void)
{
	struct capn c;
	capn_ptr n1, n2, n3;

	capn_init_malloc(&c);
	n1 = alloc_s(&c, &Node_dyn);
	n2 = alloc_s(&c, &Node_dyn);
	n3 = alloc_s(&c, &Node_dyn);
	setk(n1, F(&Node_dyn, "k"), 1);
	setk(n2, F(&Node_dyn, "k"), 2);
	setk(n3, F(&Node_dyn, "k"), 3);
	setp(n1, F(&Node_dyn, "child"), n2);
	setp(n2, F(&Node_dyn, "child"), n3);
	show("Node", "d3", &Node_dyn, n1);
	capn_free(&c);
}

static void node_self(void)
{
	struct capn c;
	capn_ptr st;

	capn_init_malloc(&c);
	st = alloc_s(&c, &Node_dyn);
	setk(st, F(&Node_dyn, "k"), 1);
	setp(st, F(&Node_dyn, "child"), st);
	show("Node", "self", &Node_dyn, st);
	capn_free(&c);
}

static void reach_set0(const char *name, const struct capn_dyn_struct *a,
                       const char *akey, const struct capn_dyn_struct *b)
{
	struct capn c;
	capn_ptr st, kid;

	capn_init_malloc(&c);
	st = alloc_s(&c, a);
	kid = alloc_s(&c, b);
	setp(st, F(a, akey), kid);
	show(name, "set0", a, st);
	capn_free(&c);
}

static void kset(const char *name, const struct capn_dyn_struct *root,
                 const char *child, const struct capn_dyn_struct *mid)
{
	struct capn c;
	capn_ptr st, kid;

	capn_init_malloc(&c);
	st = alloc_s(&c, root);
	kid = alloc_s(&c, mid);
	setk(st, F(root, "k"), 1);
	setk(kid, F(mid, "k"), 2);
	setp(st, F(root, child), kid);
	show(name, "kset", root, st);
	capn_free(&c);
}

static void zero_child(const char *name, const char *variant,
                       const struct capn_dyn_struct *root, const char *child,
                       const struct capn_dyn_struct *mid, int mid_k)
{
	struct capn c;
	capn_ptr st, kid;

	capn_init_malloc(&c);
	st = alloc_s(&c, root);
	kid = alloc_s(&c, mid);
	if (mid_k)
		setk(kid, F(mid, "k"), 0);
	setp(st, F(root, child), kid);
	show(name, variant, root, st);
	capn_free(&c);
}

static void cycle_pair(void)
{
	struct capn c;
	capn_ptr a, b;

	capn_init_malloc(&c);
	a = alloc_s(&c, &CycleA_dyn);
	b = alloc_s(&c, &CycleB_dyn);
	setp(a, F(&CycleA_dyn, "fwd"), b);
	setp(b, F(&CycleB_dyn, "back"), a);
	show("CycleA", "wire", &CycleA_dyn, a);
	capn_free(&c);
}

static void reach_wire(void)
{
	struct capn c;
	capn_ptr a, b;

	capn_init_malloc(&c);
	a = alloc_s(&c, &TaintReachA_dyn);
	b = alloc_s(&c, &TaintReachB_dyn);
	setp(a, F(&TaintReachA_dyn, "b"), b);
	setp(b, F(&TaintReachB_dyn, "a"), a);
	show("TaintReachA", "wire", &TaintReachA_dyn, a);
	capn_free(&c);
}

static void in_wire(void)
{
	struct capn c;
	capn_ptr in, loop, back;

	capn_init_malloc(&c);
	in = alloc_s(&c, &TaintIn_dyn);
	loop = alloc_s(&c, &TaintInLoop_dyn);
	back = alloc_s(&c, &TaintInBack_dyn);
	setk(in, F(&TaintIn_dyn, "k"), 1);
	setk(loop, F(&TaintInLoop_dyn, "k"), 2);
	setp(in, F(&TaintIn_dyn, "c"), loop);
	setp(loop, F(&TaintInLoop_dyn, "back"), back);
	setp(back, F(&TaintInBack_dyn, "fwd"), loop);
	show("TaintIn", "wire", &TaintIn_dyn, in);
	capn_free(&c);
}

static void flat_text(void)
{
	struct capn c, dst;
	capn_ptr st, back;
	capn_text tx;
	struct capn_dyn_error err;
	char *doc;
	const struct capn_dyn_field *t = F(&FlatText_dyn, "t");
	const struct capn_dyn_field *k = F(&FlatText_dyn, "k");

	capn_init_malloc(&c);
	st = alloc_s(&c, &FlatText_dyn);
	tx.str = "hi";
	tx.len = 2;
	tx.seg = NULL;
	capn_set_text(st, (int) t->offset, tx);
	setk(st, k, 7);
	show("FlatText", "set", &FlatText_dyn, st);
	doc = capn_dyn_to_json(&FlatText_dyn, st, CAPN_DYN_COMPACT);
	capn_init_malloc(&dst);
	memset(&err, 0, sizeof err);
	if (doc != NULL &&
	    capn_dyn_from_json(&FlatText_dyn, doc, strlen(doc), capn_root(&dst).seg,
	                       &back, &err) == 0) {
		capn_text got = capn_dyn_get_text(back, t);

		printf("decode\tFlatText\tk\t%llu\ttlen\t%d\t%s\n",
		       (unsigned long long) capn_dyn_get_bits(back, k),
		       got.str != NULL ? (int) got.len : -1, err.message);
	} else {
		printf("decode\tFlatText\tfail\t%s\n", err.message);
	}
	fflush(stdout);
	free(doc);
	capn_free(&dst);
	capn_free(&c);
}

int main(int argc, char **argv)
{
	struct sigaction sa;
	const char *schema, *variant;

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = onalarm;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGALRM, &sa, NULL);
	if (argc != 3) {
		fprintf(stderr, "usage: json-taint-rows <schema> <variant>\n");
		return 2;
	}
	schema = argv[1];
	variant = argv[2];
	if (strcmp(schema, "bits") == 0) {
		bits();
		return 0;
	}
	if (strcmp(schema, "Node") == 0 && strcmp(variant, "null") == 0)
		node_null();
	else if (strcmp(schema, "Node") == 0 && strcmp(variant, "child") == 0)
		node_child();
	else if (strcmp(schema, "Node") == 0 && strcmp(variant, "d3") == 0)
		node_d3();
	else if (strcmp(schema, "Node") == 0 && strcmp(variant, "self") == 0)
		node_self();
	else if (strcmp(schema, "TaintReachA") == 0 && strcmp(variant, "set0") == 0)
		reach_set0("TaintReachA", &TaintReachA_dyn, "b", &TaintReachB_dyn);
	else if (strcmp(schema, "TaintReachAR") == 0 && strcmp(variant, "set0") == 0)
		reach_set0("TaintReachAR", &TaintReachAR_dyn, "b", &TaintReachBR_dyn);
	else if (strcmp(schema, "TaintReachB") == 0 && strcmp(variant, "set0") == 0)
		reach_set0("TaintReachB", &TaintReachB_dyn, "a", &TaintReachA_dyn);
	else if (strcmp(schema, "TaintReachBR") == 0 && strcmp(variant, "set0") == 0)
		reach_set0("TaintReachBR", &TaintReachBR_dyn, "a", &TaintReachAR_dyn);
	else if (strcmp(schema, "TaintIn") == 0 && strcmp(variant, "kset") == 0)
		kset("TaintIn", &TaintIn_dyn, "c", &TaintInLoop_dyn);
	else if (strcmp(schema, "TaintInR") == 0 && strcmp(variant, "kset") == 0)
		kset("TaintInR", &TaintInR_dyn, "c", &TaintInLoopR_dyn);
	else if (strcmp(schema, "TaintReach") == 0 && strcmp(variant, "kset") == 0)
		kset("TaintReach", &TaintReach_dyn, "x", &TaintReachMid_dyn);
	else if (strcmp(schema, "TaintReachR") == 0 && strcmp(variant, "kset") == 0)
		kset("TaintReachR", &TaintReachR_dyn, "x", &TaintReachMidR_dyn);
	else if (strcmp(schema, "CycleA") == 0 && strcmp(variant, "set0") == 0)
		zero_child("CycleA", "set0", &CycleA_dyn, "fwd", &CycleB_dyn, 0);
	else if (strcmp(schema, "CycleB") == 0 && strcmp(variant, "set0") == 0)
		zero_child("CycleB", "set0", &CycleB_dyn, "back", &CycleA_dyn, 0);
	else if (strcmp(schema, "TaintIn") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintIn", "set1", &TaintIn_dyn, "c", &TaintInLoop_dyn, 1);
	else if (strcmp(schema, "TaintInR") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintInR", "set1", &TaintInR_dyn, "c", &TaintInLoopR_dyn, 1);
	else if (strcmp(schema, "TaintInLoop") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintInLoop", "set1", &TaintInLoop_dyn, "back", &TaintInBack_dyn, 0);
	else if (strcmp(schema, "TaintInLoopR") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintInLoopR", "set1", &TaintInLoopR_dyn, "back", &TaintInBackR_dyn, 0);
	else if (strcmp(schema, "TaintInBack") == 0 && strcmp(variant, "set0") == 0)
		zero_child("TaintInBack", "set0", &TaintInBack_dyn, "fwd", &TaintInLoop_dyn, 1);
	else if (strcmp(schema, "TaintInBackR") == 0 && strcmp(variant, "set0") == 0)
		zero_child("TaintInBackR", "set0", &TaintInBackR_dyn, "fwd", &TaintInLoopR_dyn, 1);
	else if (strcmp(schema, "TaintReach") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintReach", "set1", &TaintReach_dyn, "x", &TaintReachMid_dyn, 1);
	else if (strcmp(schema, "TaintReachR") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintReachR", "set1", &TaintReachR_dyn, "x", &TaintReachMidR_dyn, 1);
	else if (strcmp(schema, "TaintReachMid") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintReachMid", "set1", &TaintReachMid_dyn, "c", &TaintReachA_dyn, 0);
	else if (strcmp(schema, "TaintReachMidR") == 0 && strcmp(variant, "set1") == 0)
		zero_child("TaintReachMidR", "set1", &TaintReachMidR_dyn, "c", &TaintReachAR_dyn, 0);
	else if (strcmp(schema, "CycleA") == 0 && strcmp(variant, "wire") == 0)
		cycle_pair();
	else if (strcmp(schema, "TaintReachA") == 0 && strcmp(variant, "wire") == 0)
		reach_wire();
	else if (strcmp(schema, "TaintIn") == 0 && strcmp(variant, "wire") == 0)
		in_wire();
	else if (strcmp(schema, "FlatText") == 0 && strcmp(variant, "set") == 0)
		flat_text();
	else {
		fprintf(stderr, "unknown %s %s\n", schema, variant);
		return 2;
	}
	return 0;
}
