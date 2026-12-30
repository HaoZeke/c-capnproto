/* Allocation parts around capn_dyn_to_json.
 *
 * The counter is armed after the message and the descriptors exist.
 * A mark-table or name-table grow is the pair calloc(m, 8) then
 * calloc(m, 1), and m is a power of two at least 8. Pairs before the
 * first other allocation are the mark table. One allocation of the
 * name-walk object, when it is present, sits between the pairs.
 * A pair that doubles the last mark width is still the mark table.
 * The name table starts again at 8.
 * A lookup at half full grows once more.
 * Later pairs are the name table. Everything else is the document.
 *
 * Build:
 *   cc -O2 -std=c99 -D_FILE_OFFSET_BITS=64 -I lib -I compiler -I scripts \
 *      -o json-alloc-parts scripts/json-alloc-parts.c -L<libdir> -lcapnp_c -ldl
 * Run:
 *   LD_LIBRARY_PATH=<libdir> ./json-alloc-parts <shape> [n] [pretty]
 * Shapes: flat, types, layer, wide, diamond, fan, disc.
 * pretty 0 is compact. pretty 1 is spaced.
 */
#define _GNU_SOURCE
#include "capn-dyn.h"
#include "json-types.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE_CAP = 32768 };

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
static size_t sizes[SIZE_CAP];
static unsigned char grown[SIZE_CAP];
static int nsizes;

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

static void note(void *p, size_t n, int by_realloc)
{
	if (!armed || p == NULL)
		return;
	calls++;
	if (nsizes < SIZE_CAP) {
		grown[nsizes] = (unsigned char) by_realloc;
		sizes[nsizes++] = n;
	}
	live += n;
	if (live > peak)
		peak = live;
	(void) p;
}

void *malloc(size_t n)
{
	void *p;

	if (resolving)
		return scratch_alloc(n);
	if (real_malloc == NULL)
		resolve();
	p = real_malloc(n);
	note(p, n, 0);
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
	note(p, bytes, 0);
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
	note(q, n, 1);
	return q;
}

void free(void *p)
{
	if (resolving)
		return;
	if (real_free == NULL)
		resolve();
	real_free(p);
}

static int pow2_at_least_8(size_t m)
{
	return m >= 8 && (m & (m - 1)) == 0;
}

/* Keys then tags: 8*m followed by m. */
static int table_pair(size_t a, size_t b)
{
	if (a == 0 || a % 8 != 0)
		return 0;
	if (b != a / 8)
		return 0;
	return pow2_at_least_8(b);
}

static void report(const char *shape, int pretty, char *out, int err)
{
	int i = 0;
	int mark_n = 0, name_n = 0, sch_n = 0, other_n = 0;
	size_t mark_b = 0, name_b = 0, sch_b = 0, other_b = 0;
	size_t last_mark = 0;
	int seen_other = 0;

	while (i < nsizes) {
		if (i + 1 < nsizes && !grown[i] && !grown[i + 1] &&
		    table_pair(sizes[i], sizes[i + 1])) {
			size_t slots = sizes[i + 1];
			/* A lookup at exactly half full grows the mark table
			 * once more, after the name-walk object exists. That
			 * pair continues the mark slot sequence. The name
			 * table then starts again at 8. */
			int mark = !seen_other ||
			           (name_n == 0 && last_mark > 0 && slots == last_mark * 2);

			if (mark) {
				mark_n++;
				mark_b += sizes[i] + sizes[i + 1];
				last_mark = slots;
			} else {
				name_n++;
				name_b += sizes[i] + sizes[i + 1];
			}
			i += 2;
			continue;
		}
		seen_other = 1;
		/* The name-walk object is the single allocation between the
		 * mark pairs and the name pairs. String buffers, the document
		 * among them, only grow through realloc. */
		if (sch_n == 0 && name_n == 0 && !grown[i]) {
			sch_n++;
			sch_b += sizes[i];
		} else {
			other_n++;
			other_b += sizes[i];
		}
		i++;
	}
	printf("%s %d ALLOC %d SUM %zu DOC %zu ERR %d\n",
	       shape, pretty, calls, peak, out ? strlen(out) : 0, err);
	printf("MARK %d %zu NAME %d %zu SCH %d %zu OTHER %d %zu\n",
	       mark_n, mark_b, name_n, name_b, sch_n, sch_b, other_n, other_b);
	printf("SIZES");
	for (i = 0; i < nsizes; i++)
		printf(" %zu", sizes[i]);
	printf("\n");
}

static void arm(void)
{
	live = 0;
	peak = 0;
	calls = 0;
	nsizes = 0;
	armed = 1;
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

static int run_flat(int pretty)
{
	struct capn_dyn_field f;
	struct capn_dyn_struct s;
	struct capn c;
	capn_ptr root;
	char *out;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

	zf(&f, "k", CAPN_DYN_INT32);
	zs(&s, "Flat", 1, 0, &f, 1);
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 8, 0);
	if (root.type == CAPN_NULL)
		return 3;
	capn_write32(root, 0, 1);
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(&s, root, flags);
	armed = 0;
	report("FLAT", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return 0;
}

static int run_types(int n, int pretty)
{
	struct capn c;
	const struct capn_dyn_struct *schema = NULL;
	capn_ptr root;
	char *out;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

	memset(&root, 0, sizeof root);
	capn_init_malloc(&c);
	if (json_types_build(&c, n, &schema, &root) != 0)
		return 3;
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(schema, root, flags);
	armed = 0;
	report("TYPES", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return out == NULL ? 1 : 0;
}

static int run_layer(int n, int pretty)
{
	struct capn c;
	const struct capn_dyn_struct *schema = NULL;
	capn_ptr root;
	char *out;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

	memset(&root, 0, sizeof root);
	capn_init_malloc(&c);
	if (json_types_layer(&c, n, &schema, &root) != 0)
		return 3;
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(schema, root, flags);
	armed = 0;
	report("LAYER", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return out == NULL ? 1 : 0;
}

static int run_wide(int pretty)
{
	struct capn_dyn_field f;
	struct capn_dyn_struct s;
	struct capn c;
	capn_ptr root, blob;
	char *out;
	int n = 200000;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

	zf(&f, "d", CAPN_DYN_DATA);
	zs(&s, "Wide", 0, 1, &f, 1);
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 0, 1);
	blob = capn_new_list(root.seg, n, 1, 0);
	if (blob.data != NULL)
		memset(blob.data, 1, (size_t) n);
	capn_setp(root, 0, blob);
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(&s, root, flags);
	armed = 0;
	report("WIDE", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return out == NULL ? 1 : 0;
}

static int run_diamond(int pretty)
{
	struct capn_dyn_field df[2];
	struct capn_dyn_struct s;
	struct capn c;
	capn_ptr nodes[10];
	char *out;
	int i;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

	zf(&df[0], "a", CAPN_DYN_STRUCT);
	zf(&df[1], "b", CAPN_DYN_STRUCT);
	df[1].offset = 1;
	zs(&s, "D", 0, 2, df, 2);
	df[0].type.st = &s;
	df[1].type.st = &s;
	capn_init_malloc(&c);
	for (i = 0; i < 10; i++)
		nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 2);
	for (i = 0; i < 9; i++) {
		if (capn_setp(nodes[i], 0, nodes[i + 1]) != 0)
			return 3;
		if (capn_setp(nodes[i], 1, nodes[i + 1]) != 0)
			return 3;
	}
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(&s, nodes[0], flags);
	armed = 0;
	report("DIAMOND", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return out == NULL ? 1 : 0;
}

static int run_fan(int depth, int pretty)
{
	static struct capn_dyn_field cf, ef, xf;
	static struct capn_dyn_struct child, elem, fan;
	static struct capn_dyn_type ft;
	struct capn c;
	capn_ptr root, one, list;
	char *out;
	int i;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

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
	report("FAN", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return out == NULL ? 1 : 0;
}

static int run_disc(int pretty)
{
	struct capn_dyn_field fs[2];
	struct capn_dyn_struct disc;
	struct capn c;
	capn_ptr root;
	char *out;
	int flags = pretty ? 0 : CAPN_DYN_COMPACT;

	zf(&fs[0], "k", CAPN_DYN_INT32);
	fs[0].offset = 1;
	zf(&fs[1], "a", CAPN_DYN_INT32);
	fs[1].discriminant = 0;
	fs[1].offset = 2;
	zs(&disc, "Disc", 2, 0, fs, 2);
	disc.union_count = 1;
	disc.union_offset = 0;
	disc.json_has_disc = 1;
	disc.json_disc_name = "tag";
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 16, 0);
	if (root.type == CAPN_NULL)
		return 3;
	capn_write16(root, 0, 0);
	capn_write32(root, 4, 3);
	capn_write32(root, 8, 8);
	c.decode_err = 0;
	arm();
	out = capn_dyn_to_json(&disc, root, flags);
	armed = 0;
	report("DISC", pretty, out, c.decode_err);
	free(out);
	capn_free(&c);
	return out == NULL ? 1 : 0;
}

int main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "flat";
	int n = argc > 2 ? atoi(argv[2]) : 0;
	int pretty = argc > 3 ? atoi(argv[3]) : 0;

	if (strcmp(mode, "flat") == 0)
		return run_flat(pretty);
	if (strcmp(mode, "types") == 0)
		return run_types(n > 0 ? n : 2048, pretty);
	if (strcmp(mode, "layer") == 0)
		return run_layer(n > 0 ? n : 30, pretty);
	if (strcmp(mode, "wide") == 0)
		return run_wide(pretty);
	if (strcmp(mode, "diamond") == 0)
		return run_diamond(pretty);
	if (strcmp(mode, "fan") == 0)
		return run_fan(n > 0 ? n : 100, pretty);
	if (strcmp(mode, "disc") == 0)
		return run_disc(pretty);
	return 2;
}
