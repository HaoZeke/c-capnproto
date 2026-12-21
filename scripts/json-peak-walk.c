/* Walk the input message the peak driver built.
 *
 * Link this file with json-time.c and json-peak-hooks.c. s49_walk runs
 * before s49_enter, so the bytes it asks for stay outside the peak.
 * The lines are the schema, the pointer graph, and the scalar values.
 * json-peak-bound.py turns those counts into the allocation bound.
 */
#include "capn-dyn.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uintptr_t id_of(const void *p)
{
	return (uintptr_t) p;
}

struct seen_pair {
	uintptr_t a;
	uintptr_t b;
};

static int seen_has(struct seen_pair *seen, size_t n, uintptr_t a, uintptr_t b)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (seen[i].a == a && seen[i].b == b)
			return 1;
	}
	return 0;
}

static int seen_add(struct seen_pair **seen, size_t *n, size_t *cap,
                    uintptr_t a, uintptr_t b)
{
	struct seen_pair *next;

	if (a == 0 || seen_has(*seen, *n, a, b))
		return 0;
	if (*n == *cap) {
		size_t ncap = *cap ? *cap * 2 : 64;

		next = (struct seen_pair *) realloc(*seen, ncap * sizeof *next);
		if (next == NULL)
			return -1;
		*seen = next;
		*cap = ncap;
	}
	(*seen)[*n].a = a;
	(*seen)[*n].b = b;
	(*n)++;
	return 1;
}

static int escape_extra(const char *s, int len)
{
	int i, extra = 0;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) s[i];

		if (c == '"' || c == '\\' || c == '\b' || c == '\f' || c == '\n' ||
		    c == '\r' || c == '\t')
			extra += 1;
		else if (c < 0x20)
			extra += 5;
	}
	return extra;
}

static int digit_span(unsigned v)
{
	int n = 1;

	while (v >= 10) {
		v /= 10;
		n++;
	}
	return n;
}

static void dump_schema(const struct capn_dyn_struct *s, struct seen_pair **seen,
                        size_t *n, size_t *cap)
{
	int i;

	if (s == NULL)
		return;
	if (seen_add(seen, n, cap, id_of(s), 0) != 1)
		return;
	printf("W SCH %lx %s %d %u %u %u %u %u\n",
	       (unsigned long) id_of(s), s->name != NULL ? s->name : "-",
	       s->nfields, (unsigned) s->data_words, (unsigned) s->pointers,
	       (unsigned) s->union_count, (unsigned) s->union_offset,
	       (unsigned) s->json_has_disc);
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		const struct capn_dyn_type *el = f->type.elem;
		const char *pre = f->json_prefix != NULL ? f->json_prefix : "-";

		printf("W FLD %lx %d %s %u %u %d %d %u %lx %d %lx %s\n",
		       (unsigned long) id_of(s), i,
		       f->name != NULL ? f->name : "-",
		       (unsigned) f->type.kind, (unsigned) f->offset,
		       f->json_flatten ? 1 : 0, f->is_group ? 1 : 0,
		       (unsigned) f->discriminant,
		       (unsigned long) id_of(f->type.st),
		       el != NULL ? (int) el->kind : -1,
		       (unsigned long) (el != NULL ? id_of(el->st) : 0),
		       pre[0] != 0 ? pre : "-");
		if (f->type.st != NULL)
			dump_schema(f->type.st, seen, n, cap);
		if (el != NULL && el->st != NULL)
			dump_schema(el->st, seen, n, cap);
	}
}

static void dump_fields(const struct capn_dyn_struct *s, capn_ptr st,
                        struct seen_pair **seen, size_t *n, size_t *cap);

static void dump_list(const struct capn_dyn_struct *owner, capn_ptr parent,
                      int fi, capn_ptr list, int ekind,
                      const struct capn_dyn_struct *est,
                      struct seen_pair **seen, size_t *n, size_t *cap)
{
	int count = capn_ptr_len(list);
	int i;
	unsigned long data = (unsigned long) id_of(parent.data);
	unsigned long sch = (unsigned long) id_of(owner);

	if (count < 0)
		count = 0;
	printf("W LST %lx %lx %d %d %d %lx\n", data, sch, fi, count, ekind,
	       (unsigned long) id_of(est));
	if (ekind == CAPN_DYN_STRUCT && est != NULL) {
		for (i = 0; i < count; i++) {
			capn_ptr el = capn_getp(list, i, 0);

			printf("W ELM %lx %lx %d %d %lx\n", data, sch, fi, i,
			       (unsigned long) id_of(el.data));
			if (el.type != CAPN_NULL && el.data != NULL)
				dump_fields(est, el, seen, n, cap);
		}
		return;
	}
	if (ekind == CAPN_DYN_INT8 || ekind == CAPN_DYN_UINT8 ||
	    ekind == CAPN_DYN_DATA || ekind < 0) {
		capn_list8 bytes;
		int digits = 0;

		bytes.p = list;
		for (i = 0; i < count; i++)
			digits += digit_span(capn_get8(bytes, i));
		printf("W BYT %lx %lx %d %d %d\n", data, sch, fi, count, digits);
	}
}

static void dump_fields(const struct capn_dyn_struct *s, capn_ptr st,
                        struct seen_pair **seen, size_t *n, size_t *cap)
{
	int i;
	int added;
	unsigned long data;
	unsigned long sch;

	if (s == NULL || st.data == NULL)
		return;
	data = (unsigned long) id_of(st.data);
	sch = (unsigned long) id_of(s);
	added = seen_add(seen, n, cap, id_of(st.data), id_of(s));
	if (added != 1)
		return;
	printf("W INS %lx %lx\n", data, sch);
	if (s->union_count > 0)
		printf("W WH %lx %lx %d\n", data, sch, capn_dyn_which(s, st));
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		int kind = f->type.kind;

		if (f->is_group && f->type.st != NULL) {
			dump_fields(f->type.st, st, seen, n, cap);
			continue;
		}
		if (kind == CAPN_DYN_STRUCT || kind == CAPN_DYN_LIST ||
		    kind == CAPN_DYN_TEXT || kind == CAPN_DYN_DATA) {
			capn_ptr child = capn_getp(st, (int) f->offset, 1);

			if (kind == CAPN_DYN_TEXT) {
				capn_text none;
				capn_text t;
				int len;

				if (child.type == CAPN_NULL || child.data == NULL)
					continue;
				memset(&none, 0, sizeof none);
				t = capn_get_text(st, (int) f->offset, none);
				len = t.len > 0 ? (int) t.len : 0;
				printf("W TXT %lx %lx %d %d %d\n", data, sch, i, len,
				       t.str != NULL ? escape_extra(t.str, len) : 0);
				continue;
			}
			if (kind == CAPN_DYN_DATA) {
				if (child.type == CAPN_NULL)
					continue;
				dump_list(s, st, i, child, CAPN_DYN_UINT8, NULL, seen, n, cap);
				continue;
			}
			printf("W PTR %lx %lx %d %lx\n", data, sch, i,
			       (unsigned long) id_of(child.data));
			if (kind == CAPN_DYN_LIST) {
				int ek = f->type.elem != NULL ? (int) f->type.elem->kind : -1;

				dump_list(s, st, i, child, ek,
				          f->type.elem != NULL ? f->type.elem->st : NULL,
				          seen, n, cap);
			} else if (child.type != CAPN_NULL && child.data != NULL &&
			           f->type.st != NULL) {
				dump_fields(f->type.st, child, seen, n, cap);
			}
			continue;
		}
		{
			uint64_t bits = capn_dyn_get_bits(st, f);

			if (bits != 0)
				printf("W NUM %lx %lx %d %llu\n", data, sch, i,
				       (unsigned long long) bits);
		}
	}
}

void s49_walk(const struct capn_dyn_struct *schema, capn_ptr root, int pretty)
{
	struct capn *c = root.seg != NULL ? root.seg->capn : NULL;
	size_t used = 0;
	int err = 0;
	int nest = CAPN_NESTING_DEFAULT;
	int plain = pretty == 2 || pretty == 3;
	int spaced = pretty == 1 || pretty == 3;
	struct seen_pair *schemas = NULL;
	struct seen_pair *insts = NULL;
	size_t sn = 0, sc = 0, in = 0, ic = 0;

	if (c != NULL) {
		used = c->traversal_used;
		err = c->decode_err;
		if (c->nesting_limit > 0)
			nest = c->nesting_limit;
		/* The dump follows every pointer. The encode applies nest.
		 * A raised limit here keeps the walk off the encode's budget.
		 * The saved used and the saved limit go back before the encode. */
		c->nesting_limit = 1000000;
	}
	printf("W META %d %d %d %lx %lx\n", spaced ? 1 : 0, plain ? 1 : 0, nest,
	       (unsigned long) id_of(schema), (unsigned long) id_of(root.data));
	dump_schema(schema, &schemas, &sn, &sc);
	dump_fields(schema, root, &insts, &in, &ic);
	printf("W END\n");
	fflush(stdout);
	free(schemas);
	free(insts);
	if (c != NULL) {
		c->traversal_used = used;
		c->decode_err = err;
		c->nesting_limit = nest == CAPN_NESTING_DEFAULT ? 0 : nest;
	}
}
