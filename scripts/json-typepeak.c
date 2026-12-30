/* Requested-byte peak and allocation count around capn_dyn_to_json.
 *
 * flat: one int field and no flatten edge. The count is the allocation
 * row. types: the star from json-types.h. The root has n flatten
 * fields, each to a distinct leaf. The counter is armed around the
 * encode, after the message and the descriptors exist.
 *
 * Build:
 *   cc -O2 -std=c99 -D_FILE_OFFSET_BITS=64 -I lib -I compiler -I scripts \
 *      -o json-typepeak scripts/json-typepeak.c -L<libdir> -lcapnp_c
 * Run:
 *   LD_LIBRARY_PATH=<libdir> ./json-typepeak flat 0
 *   LD_LIBRARY_PATH=<libdir> ./json-typepeak types 2048 0
 *   LD_LIBRARY_PATH=<libdir> ./json-typepeak layer 30 2
 *   LD_LIBRARY_PATH=<libdir> ./json-typepeak fan 100 0
 * Flag 0 is compact. Flag 1 is spaced. Flag 2 is compact and plain.
 * Flag 3 is plain.
 */
#define _GNU_SOURCE
#include "capn-dyn.h"
#include "json-types.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PEAK_SLOTS = 65536 };

static void *(*real_malloc)(size_t);
static void *(*real_calloc)(size_t, size_t);
static void *(*real_realloc)(void *, size_t);
static void (*real_free)(void *);
static int resolving;
static char scratch[8192];
static size_t scratch_at;
static int armed;
static size_t live, peak;
static int calls;
static int slot_overflow;

struct peak_slot {
	void *p;
	size_t n;
};

static struct peak_slot slots[PEAK_SLOTS];
static int nslots;

static void *scratch_alloc(size_t n)
{
	void *p;

	n = (n + 15u) & ~(size_t) 15u;
	if (n == 0)
		n = 16;
	if (scratch_at + n > sizeof scratch)
		return NULL;
	p = scratch + scratch_at;
	scratch_at += n;
	return p;
}

static void resolve(void)
{
	resolving = 1;
	real_malloc = (void *(*)(size_t)) dlsym(RTLD_NEXT, "malloc");
	real_calloc = (void *(*)(size_t, size_t)) dlsym(RTLD_NEXT, "calloc");
	real_realloc = (void *(*)(void *, size_t)) dlsym(RTLD_NEXT, "realloc");
	real_free = (void (*)(void *)) dlsym(RTLD_NEXT, "free");
	resolving = 0;
}

static void note(void *p, size_t n)
{
	if (!armed || p == NULL)
		return;
	calls++;
	if (nslots >= PEAK_SLOTS) {
		slot_overflow = 1;
		return;
	}
	slots[nslots].p = p;
	slots[nslots].n = n;
	nslots++;
	live += n;
	if (live > peak)
		peak = live;
}

static void drop(void *p)
{
	int i;

	if (!armed || p == NULL)
		return;
	for (i = 0; i < nslots; i++) {
		if (slots[i].p != p)
			continue;
		live -= slots[i].n;
		slots[i] = slots[nslots - 1];
		nslots--;
		return;
	}
}

void *malloc(size_t n)
{
	void *p;

	if (resolving)
		return scratch_alloc(n);
	if (real_malloc == NULL)
		resolve();
	p = real_malloc(n);
	note(p, n);
	return p;
}

void *calloc(size_t m, size_t n)
{
	void *p;
	size_t bytes;

	if (resolving)
		return scratch_alloc(m * n);
	if (real_calloc == NULL)
		resolve();
	p = real_calloc(m, n);
	bytes = m * n;
	if (m != 0 && bytes / m != n)
		bytes = 0;
	note(p, bytes);
	return p;
}

void *realloc(void *p, size_t n)
{
	void *q;

	if (resolving)
		return scratch_alloc(n);
	if (real_realloc == NULL)
		resolve();
	q = real_realloc(p, n);
	if (q == NULL)
		return NULL;
	drop(p);
	note(q, n);
	return q;
}

void free(void *p)
{
	if (resolving)
		return;
	if (real_free == NULL)
		resolve();
	drop(p);
	real_free(p);
}

static void arm(void)
{
	nslots = 0;
	live = 0;
	peak = 0;
	calls = 0;
	slot_overflow = 0;
	armed = 1;
}

/* 0 compact, 1 spaced, 2 compact|plain, 3 plain. */
static int json_flags(int pretty)
{
	if (pretty == 2)
		return CAPN_DYN_COMPACT | CAPN_DYN_PLAIN;
	if (pretty == 3)
		return CAPN_DYN_PLAIN;
	if (pretty == 1)
		return 0;
	return CAPN_DYN_COMPACT;
}

static void zf(struct capn_dyn_field *f, const char *name, uint8_t kind)
{
	memset(f, 0, sizeof *f);
	f->name = name;
	f->type.kind = kind;
	f->discriminant = CAPN_DYN_NO_DISCRIMINANT;
}

static void zs(struct capn_dyn_struct *s, const char *name, uint16_t words,
               uint16_t ptrs, struct capn_dyn_field *fields, int nfields)
{
	memset(s, 0, sizeof *s);
	s->name = name;
	s->data_words = words;
	s->pointers = ptrs;
	s->fields = fields;
	s->nfields = nfields;
}

/* A list of `depth` structs, each pointing at one shared child struct.
 * The child type is reached from the element type, so the mark table
 * records more than one struct. */
static int run_fan(int depth, int pretty)
{
	static struct capn_dyn_field cf, ef, xf;
	static struct capn_dyn_struct child, elem, fan;
	static struct capn_dyn_type ft;
	struct capn c;
	capn_ptr root, one, list;
	char *out;
	int i;
	int flags = json_flags(pretty);

	zf(&cf, "k", CAPN_DYN_INT32);
	zs(&child, "Child", 1, 0, &cf, 1);
	zf(&ef, "c", CAPN_DYN_STRUCT);
	ef.type.st = &child;
	zs(&elem, "E", 0, 1, &ef, 1);
	memset(&ft, 0, sizeof ft);
	ft.kind = CAPN_DYN_STRUCT;
	ft.st = &elem;
	zf(&xf, "xs", CAPN_DYN_LIST);
	xf.type.elem = &ft;
	zs(&fan, "Fan", 0, 1, &xf, 1);
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 0, 1);
	one = capn_new_struct(root.seg, 8, 0);
	capn_write32(one, 0, 7);
	list = capn_new_struct_list(root.seg, depth, 0, 1);
	if (capn_setp(root, 0, list) != 0)
		return 3;
	for (i = 0; i < depth; i++) {
		capn_ptr el = capn_getp(list, i, 0);

		if (el.type == CAPN_NULL)
			return 3;
		if (capn_setp(el, 0, one) != 0)
			return 3;
	}
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(&fan, root, flags);
	armed = 0;
	printf("FAN %d %d ALLOC %d PEAK %zu DOC %zu ERR %d OVER %d\n",
	       depth, pretty, calls, peak, out ? strlen(out) : 0,
	       c.decode_err, slot_overflow);
	free(out);
	capn_free(&c);
	return slot_overflow || out == NULL ? 1 : 0;
}

static int run_flat(int pretty)
{
	struct capn_dyn_field f;
	struct capn_dyn_struct s;
	struct capn c;
	capn_ptr root;
	char *out;
	int flags = json_flags(pretty);

	memset(&f, 0, sizeof f);
	f.name = "k";
	f.type.kind = CAPN_DYN_INT32;
	f.discriminant = CAPN_DYN_NO_DISCRIMINANT;
	memset(&s, 0, sizeof s);
	s.name = "Flat";
	s.data_words = 1;
	s.fields = &f;
	s.nfields = 1;
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 8, 0);
	if (root.type == CAPN_NULL)
		return 3;
	capn_write32(root, 0, 1);
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(&s, root, flags);
	armed = 0;
	printf("FLAT %d ALLOC %d PEAK %zu DOC %zu ERR %d OVER %d\n",
	       pretty, calls, peak, out ? strlen(out) : 0, c.decode_err, slot_overflow);
	free(out);
	capn_free(&c);
	return slot_overflow ? 1 : 0;
}

static int run_types(int n, int pretty)
{
	struct capn c;
	const struct capn_dyn_struct *schema = NULL;
	capn_ptr root;
	char *out;
	int flags = json_flags(pretty);

	memset(&root, 0, sizeof root);
	capn_init_malloc(&c);
	if (json_types_build(&c, n, &schema, &root) != 0)
		return 3;
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(schema, root, flags);
	armed = 0;
	printf("TYPES %d %d ALLOC %d PEAK %zu DOC %zu ERR %d OVER %d\n",
	       n, pretty, calls, peak, out ? strlen(out) : 0, c.decode_err, slot_overflow);
	free(out);
	capn_free(&c);
	return slot_overflow || out == NULL ? 1 : 0;
}

int main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "flat";
	int n = argc > 2 ? atoi(argv[2]) : 2048;
	int pretty = argc > 3 ? atoi(argv[3]) : 0;

	if (strcmp(mode, "fan") == 0)
		return run_fan(n > 0 ? n : 100, pretty);
	if (strcmp(mode, "flat") == 0)
		return run_flat(pretty);
	if (strcmp(mode, "types") == 0)
		return run_types(n, pretty);
	if (strcmp(mode, "wlist") == 0 || strcmp(mode, "fdag") == 0 ||
	    strcmp(mode, "pdag") == 0) {
		struct capn c;
		const struct capn_dyn_struct *schema = NULL;
		capn_ptr root;
		char *out;
		int flags = json_flags(pretty);
		int rc;

		memset(&root, 0, sizeof root);
		capn_init_malloc(&c);
		if (strcmp(mode, "wlist") == 0)
			rc = json_types_wlist(&c, n > 0 ? n : 64, &schema, &root);
		else if (strcmp(mode, "pdag") == 0)
			rc = json_types_pdag(&c, n > 0 ? n : 8, &schema, &root);
		else
			rc = json_types_fdag(&c, n > 0 ? n : 24, &schema, &root);
		if (rc != 0)
			return 3;
		c.decode_err = 0;
		arm();
		out = capn_dyn_to_json(schema, root, flags);
		armed = 0;
		printf("%s %d %d ALLOC %d PEAK %zu DOC %zu ERR %d OVER %d\n",
		       mode, n, pretty, calls, peak, out ? strlen(out) : 0,
		       c.decode_err, slot_overflow);
		free(out);
		capn_free(&c);
		return slot_overflow || out == NULL ? 1 : 0;
	}
	if (strcmp(mode, "star") == 0) {
		struct capn c;
		const struct capn_dyn_struct *schema = NULL;
		capn_ptr root;
		char *out;
		int flags = json_flags(pretty);

		memset(&root, 0, sizeof root);
		capn_init_malloc(&c);
		if (json_types_star(&c, n > 0 ? n : 2048, &schema, &root) != 0)
			return 3;
		c.decode_err = 0;
		arm();
		out = capn_dyn_to_json(schema, root, flags);
		armed = 0;
		printf("STAR %d %d ALLOC %d PEAK %zu DOC %zu ERR %d OVER %d\n",
		       n > 0 ? n : 2048, pretty, calls, peak, out ? strlen(out) : 0,
		       c.decode_err, slot_overflow);
		free(out);
		capn_free(&c);
		return slot_overflow || out == NULL ? 1 : 0;
	}
	if (strcmp(mode, "layer") == 0) {
		struct capn c;
		const struct capn_dyn_struct *schema = NULL;
		capn_ptr root;
		char *out;
		int flags = json_flags(pretty);

		memset(&root, 0, sizeof root);
		capn_init_malloc(&c);
		if (json_types_layer(&c, n > 0 ? n : 30, &schema, &root) != 0)
			return 3;
		c.decode_err = 0;
		arm();
		out = capn_dyn_to_json(schema, root, flags);
		armed = 0;
		printf("LAYER %d %d ALLOC %d PEAK %zu DOC %zu ERR %d OVER %d\n",
		       n > 0 ? n : 30, pretty, calls, peak, out ? strlen(out) : 0,
		       c.decode_err, slot_overflow);
		free(out);
		capn_free(&c);
		return slot_overflow || out == NULL ? 1 : 0;
	}
	return 2;
}
