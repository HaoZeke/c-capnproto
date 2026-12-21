/* Generated flatten star of distinct struct types.
 *
 * The root has `n` flatten fields. Field i points at leaf type i.
 * Leaf i stores int k<i> and text t<i>. The names differ, so the merged
 * object is one flat record. Depth is two, under the nesting limit.
 * The descriptors are heap storage and stay live for the
 * rest of the process.
 *
 * The text is 64 bytes so the JSON buffer, which starts at 256 and
 * doubles, is the largest block of the encode.
 */
#ifndef JSON_TYPES_H
#define JSON_TYPES_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void json_types_zf(struct capn_dyn_field *f, const char *name, uint8_t kind)
{
	memset(f, 0, sizeof *f);
	f->name = name;
	f->type.kind = kind;
	f->discriminant = CAPN_DYN_NO_DISCRIMINANT;
}

static void json_types_zs(struct capn_dyn_struct *s, const char *name,
                          uint16_t words, uint16_t ptrs,
                          struct capn_dyn_field *fields, int nfields)
{
	memset(s, 0, sizeof *s);
	s->name = name;
	s->data_words = words;
	s->pointers = ptrs;
	s->fields = fields;
	s->nfields = nfields;
}

static int json_types_build(struct capn *c, int n,
                            const struct capn_dyn_struct **schema, capn_ptr *root)
{
	struct capn_dyn_struct *hs;
	struct capn_dyn_field *rf, *lf;
	char (*nm)[16];
	capn_ptr top, *nodes;
	capn_text tx;
	static const char body[] =
		"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	int i;

	if (n < 2)
		n = 2;
	if (n > 65535)
		n = 65535;
	hs = calloc((size_t) n + 1, sizeof *hs);
	rf = calloc((size_t) n, sizeof *rf);
	lf = calloc((size_t) n * 2, sizeof *lf);
	nm = calloc((size_t) n * 2, sizeof *nm);
	nodes = calloc((size_t) n, sizeof *nodes);
	if (hs == NULL || rf == NULL || lf == NULL || nm == NULL || nodes == NULL)
		return -1;
	memset(&tx, 0, sizeof tx);
	tx.len = 64;
	tx.str = body;
	for (i = 0; i < n; i++) {
		struct capn_dyn_field *f = &lf[i * 2];

		snprintf(nm[i * 2], 16, "k%d", i);
		snprintf(nm[i * 2 + 1], 16, "t%d", i);
		json_types_zf(&f[0], nm[i * 2], CAPN_DYN_INT32);
		json_types_zf(&f[1], nm[i * 2 + 1], CAPN_DYN_TEXT);
		json_types_zs(&hs[i + 1], "L", 1, 1, f, 2);
		json_types_zf(&rf[i], "n", CAPN_DYN_STRUCT);
		rf[i].json_flatten = 1;
		rf[i].offset = (uint32_t) i;
		rf[i].type.st = &hs[i + 1];
	}
	json_types_zs(&hs[0], "Root", 0, (uint16_t) n, rf, n);
	top = capn_new_struct(capn_root(c).seg, 0, n);
	if (top.type == CAPN_NULL)
		return -1;
	for (i = 0; i < n; i++) {
		nodes[i] = capn_new_struct(top.seg, 8, 1);
		if (nodes[i].type == CAPN_NULL)
			return -1;
		capn_write32(nodes[i], 0, 1);
		if (capn_set_text(nodes[i], 0, tx) != 0)
			return -1;
		if (capn_setp(top, i, nodes[i]) != 0)
			return -1;
	}
	*schema = &hs[0];
	*root = top;
	return 0;
}

/* n distinct struct types. Each layer but the last has two struct
 * fields, a and b, both of the next type. The last layer stores int k
 * and text t. The message sets a and leaves b null, so the bytes are
 * one chain. The name walk follows the set pointer.
 * t is 640 bytes so the JSON buffer is the largest block. */
static int json_types_layer(struct capn *c, int n,
                            const struct capn_dyn_struct **schema, capn_ptr *root)
{
	enum { TEXTN = 640 };
	struct capn_dyn_struct *hs;
	struct capn_dyn_field *lf;
	capn_ptr *nodes;
	capn_text tx;
	static char body[TEXTN + 1];
	static int body_ready;
	int i;

	if (!body_ready) {
		memset(body, 'a', TEXTN);
		body[TEXTN] = 0;
		body_ready = 1;
	}
	if (n < 2)
		n = 2;
	if (n > 64)
		n = 64;
	hs = (struct capn_dyn_struct *) calloc((size_t) n, sizeof *hs);
	lf = (struct capn_dyn_field *) calloc((size_t) n * 2, sizeof *lf);
	nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
	if (hs == NULL || lf == NULL || nodes == NULL)
		return -1;
	json_types_zf(&lf[0], "k", CAPN_DYN_INT32);
	json_types_zf(&lf[1], "t", CAPN_DYN_TEXT);
	json_types_zs(&hs[n - 1], "Leaf", 1, 1, &lf[0], 2);
	for (i = 0; i < n - 1; i++) {
		struct capn_dyn_field *f = &lf[(i + 1) * 2];

		json_types_zf(&f[0], "a", CAPN_DYN_STRUCT);
		json_types_zf(&f[1], "b", CAPN_DYN_STRUCT);
		f[1].offset = 1;
		f[0].type.st = &hs[i + 1];
		f[1].type.st = &hs[i + 1];
		json_types_zs(&hs[i], "Layer", 0, 2, f, 2);
	}
	memset(&tx, 0, sizeof tx);
	tx.len = TEXTN;
	tx.str = body;
	for (i = 0; i < n; i++) {
		if (i + 1 == n)
			nodes[i] = capn_new_struct(capn_root(c).seg, 8, 1);
		else
			nodes[i] = capn_new_struct(capn_root(c).seg, 0, 2);
		if (nodes[i].type == CAPN_NULL)
			return -1;
	}
	capn_write32(nodes[n - 1], 0, 1);
	if (capn_set_text(nodes[n - 1], 0, tx) != 0)
		return -1;
	for (i = 0; i + 1 < n; i++) {
		if (capn_setp(nodes[i], 0, nodes[i + 1]) != 0)
			return -1;
	}
	*schema = &hs[0];
	*root = nodes[0];
	return 0;
}

/* Wide element in a list. depth is the field count, clamped to 2..64.
 * The list length is 256. Names are distinct, so the plain check
 * accepts the struct. The text of the encode is the list itself. */
static int json_types_wlist(struct capn *c, int nfields,
                            const struct capn_dyn_struct **schema, capn_ptr *root)
{
	enum { LEN = 256, MAXF = 64 };
	struct capn_dyn_struct *wide, *wrap;
	struct capn_dyn_field *wf, *xf;
	struct capn_dyn_type *et;
	char (*nm)[8];
	capn_ptr list, top;
	int i;

	if (nfields < 2)
		nfields = 2;
	if (nfields > MAXF)
		nfields = MAXF;
	wide = (struct capn_dyn_struct *) calloc(1, sizeof *wide);
	wrap = (struct capn_dyn_struct *) calloc(1, sizeof *wrap);
	wf = (struct capn_dyn_field *) calloc((size_t) nfields, sizeof *wf);
	xf = (struct capn_dyn_field *) calloc(1, sizeof *xf);
	et = (struct capn_dyn_type *) calloc(1, sizeof *et);
	nm = (char (*)[8]) calloc((size_t) nfields, sizeof *nm);
	if (wide == NULL || wrap == NULL || wf == NULL || xf == NULL || et == NULL ||
	    nm == NULL)
		return -1;
	for (i = 0; i < nfields; i++) {
		snprintf(nm[i], sizeof nm[i], "f%d", i);
		json_types_zf(&wf[i], nm[i], CAPN_DYN_INT32);
		wf[i].offset = (uint32_t) i;
	}
	json_types_zs(wide, "Wide", (uint16_t) ((nfields + 1) / 2), 0, wf, nfields);
	et->kind = CAPN_DYN_STRUCT;
	et->st = wide;
	json_types_zf(xf, "xs", CAPN_DYN_LIST);
	xf->type.elem = et;
	json_types_zs(wrap, "Wrap", 0, 1, xf, 1);
	top = capn_new_struct(capn_root(c).seg, 0, 1);
	list = capn_new_struct_list(capn_root(c).seg, LEN,
	                            (int) wide->data_words * 8, 0);
	if (top.type == CAPN_NULL || list.type == CAPN_NULL)
		return -1;
	if (capn_setp(top, 0, list) != 0)
		return -1;
	*schema = wrap;
	*root = top;
	return 0;
}

/* Layered flatten DAG. Each layer but the last has two flatten fields,
 * prefixes a and b, both pointing at the next type. The message sets
 * pointer 0 only, so the bytes are one chain and the name walk follows
 * that chain. The leaf text is 3072 bytes. json_types_pdag fills both
 * pointers, so that walk follows the whole tree. */
static int json_types_fdag(struct capn *c, int n,
                           const struct capn_dyn_struct **schema, capn_ptr *root)
{
	enum { TEXTN = 3072 };
	struct capn_dyn_struct *hs;
	struct capn_dyn_field *lf;
	capn_ptr *nodes;
	capn_text tx;
	static char body[TEXTN + 1];
	static int body_ready;
	int i;

	if (!body_ready) {
		memset(body, 'a', TEXTN);
		body[TEXTN] = 0;
		body_ready = 1;
	}
	if (n < 2)
		n = 2;
	if (n > 64)
		n = 64;
	hs = (struct capn_dyn_struct *) calloc((size_t) n, sizeof *hs);
	lf = (struct capn_dyn_field *) calloc((size_t) n * 2, sizeof *lf);
	nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
	if (hs == NULL || lf == NULL || nodes == NULL)
		return -1;
	json_types_zf(&lf[0], "t", CAPN_DYN_TEXT);
	json_types_zs(&hs[n - 1], "Leaf", 0, 1, &lf[0], 1);
	for (i = 0; i < n - 1; i++) {
		struct capn_dyn_field *f = &lf[(i + 1) * 2];

		json_types_zf(&f[0], "a", CAPN_DYN_STRUCT);
		json_types_zf(&f[1], "b", CAPN_DYN_STRUCT);
		f[0].json_flatten = 1;
		f[1].json_flatten = 1;
		f[0].json_prefix = "a";
		f[1].json_prefix = "b";
		f[1].offset = 1;
		f[0].type.st = &hs[i + 1];
		f[1].type.st = &hs[i + 1];
		json_types_zs(&hs[i], "Layer", 0, 2, f, 2);
	}
	memset(&tx, 0, sizeof tx);
	tx.len = TEXTN;
	tx.str = body;
	for (i = 0; i < n; i++) {
		if (i + 1 == n)
			nodes[i] = capn_new_struct(capn_root(c).seg, 0, 1);
		else
			nodes[i] = capn_new_struct(capn_root(c).seg, 0, 2);
		if (nodes[i].type == CAPN_NULL)
			return -1;
	}
	if (capn_set_text(nodes[n - 1], 0, tx) != 0)
		return -1;
	for (i = 0; i + 1 < n; i++) {
		if (capn_setp(nodes[i], 0, nodes[i + 1]) != 0)
			return -1;
	}
	*schema = &hs[0];
	*root = nodes[0];
	return 0;
}

/* Same prefixes as json_types_fdag. Both pointers are set, and the leaf
 * is one int, so the document is the full distinct-prefix tree. */
static int json_types_pdag(struct capn *c, int n,
                           const struct capn_dyn_struct **schema, capn_ptr *root)
{
	struct capn_dyn_struct *hs;
	struct capn_dyn_field *lf;
	capn_ptr *nodes;
	int i;

	if (n < 2)
		n = 2;
	if (n > 16)
		n = 16;
	hs = (struct capn_dyn_struct *) calloc((size_t) n, sizeof *hs);
	lf = (struct capn_dyn_field *) calloc((size_t) n * 2, sizeof *lf);
	nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
	if (hs == NULL || lf == NULL || nodes == NULL)
		return -1;
	json_types_zf(&lf[0], "t", CAPN_DYN_INT32);
	json_types_zs(&hs[n - 1], "Leaf", 1, 0, &lf[0], 1);
	for (i = 0; i < n - 1; i++) {
		struct capn_dyn_field *f = &lf[(i + 1) * 2];

		json_types_zf(&f[0], "a", CAPN_DYN_STRUCT);
		json_types_zf(&f[1], "b", CAPN_DYN_STRUCT);
		f[0].json_flatten = 1;
		f[1].json_flatten = 1;
		f[0].json_prefix = "a";
		f[1].json_prefix = "b";
		f[1].offset = 1;
		f[0].type.st = &hs[i + 1];
		f[1].type.st = &hs[i + 1];
		json_types_zs(&hs[i], "Layer", 0, 2, f, 2);
	}
	for (i = 0; i < n; i++) {
		if (i + 1 == n)
			nodes[i] = capn_new_struct(capn_root(c).seg, 8, 0);
		else
			nodes[i] = capn_new_struct(capn_root(c).seg, 0, 2);
		if (nodes[i].type == CAPN_NULL)
			return -1;
	}
	capn_write32(nodes[n - 1], 0, 1);
	for (i = 0; i + 1 < n; i++) {
		if (capn_setp(nodes[i], 0, nodes[i + 1]) != 0)
			return -1;
		if (capn_setp(nodes[i], 1, nodes[i + 1]) != 0)
			return -1;
	}
	*schema = &hs[0];
	*root = nodes[0];
	return 0;
}

/* n types. Root field i is named r<i> and points at type i.
 * Type i stores one int. No flatten edge. */
static int json_types_star(struct capn *c, int n,
                           const struct capn_dyn_struct **schema, capn_ptr *root)
{
	struct capn_dyn_struct *hs;
	struct capn_dyn_field *rf, *lf;
	char (*nm)[16];
	capn_ptr top, node;
	int i;

	if (n < 2)
		n = 2;
	if (n > 65535)
		n = 65535;
	hs = (struct capn_dyn_struct *) calloc((size_t) n + 1, sizeof *hs);
	rf = (struct capn_dyn_field *) calloc((size_t) n, sizeof *rf);
	lf = (struct capn_dyn_field *) calloc((size_t) n, sizeof *lf);
	nm = (char (*)[16]) calloc((size_t) n * 2, sizeof *nm);
	if (hs == NULL || rf == NULL || lf == NULL || nm == NULL)
		return -1;
	for (i = 0; i < n; i++) {
		snprintf(nm[i], 16, "k%d", i);
		snprintf(nm[n + i], 16, "r%d", i);
		json_types_zf(&lf[i], nm[i], CAPN_DYN_INT32);
		json_types_zs(&hs[i + 1], "L", 1, 0, &lf[i], 1);
		json_types_zf(&rf[i], nm[n + i], CAPN_DYN_STRUCT);
		rf[i].offset = (uint32_t) i;
		rf[i].type.st = &hs[i + 1];
	}
	json_types_zs(&hs[0], "Root", 0, (uint16_t) n, rf, n);
	top = capn_new_struct(capn_root(c).seg, 0, n);
	if (top.type == CAPN_NULL)
		return -1;
	for (i = 0; i < n; i++) {
		node = capn_new_struct(top.seg, 8, 0);
		if (node.type == CAPN_NULL)
			return -1;
		capn_write32(node, 0, 1);
		if (capn_setp(top, i, node) != 0)
			return -1;
	}
	*schema = &hs[0];
	*root = top;
	return 0;
}

#endif
