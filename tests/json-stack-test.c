/* Each shape runs on a pthread whose stack is a 16 MiB buffer painted
 * with 0xA5. The buffer is the paint surface. The high-water mark is
 * read after the thread joins.
 * Depth is the number of structs. The marks are the high-water at
 * depths 16, 32 and 64.
 * Sixteen steps, depth 16 through depth 32, produce g16.
 * g32 covers the thirty-two steps from depth 32 out to depth 64.
 * The pass condition is linear growth: |g32 - 2*g16| <= one page.
 * The page tolerance covers frame alignment and the group cycle's
 * extra visit on the back edge.
 * The main thread also checks the 70-struct prefixes and the chain of
 * 2000. Those checks use the process stack. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "capn-dyn.h"
#include "capnp_c.h"

enum { PAINT_BYTES = 16 * 1024 * 1024 };

static void zfield(struct capn_dyn_field *f, const char *name, uint8_t kind)
{
	memset(f, 0, sizeof *f);
	f->name = name;
	f->type.kind = kind;
	f->discriminant = CAPN_DYN_NO_DISCRIMINANT;
}

static void zstruct(struct capn_dyn_struct *s, const char *name, uint16_t ptrs,
                    struct capn_dyn_field *fields, int nfields)
{
	memset(s, 0, sizeof *s);
	s->name = name;
	s->pointers = ptrs;
	s->fields = fields;
	s->nfields = nfields;
}

static int stack_box(void)
{
	struct capn_dyn_field bf;
	struct capn_dyn_struct box;
	struct capn c;
	capn_ptr root, cur;
	char *out;
	int i;

	zfield(&bf, "p", CAPN_DYN_STRUCT);
	zstruct(&box, "Box", 1, &bf, 1);
	bf.type.st = &box;
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 0, 1);
	cur = root;
	for (i = 1; i < 70; i++) {
		capn_ptr nxt = capn_new_struct(cur.seg, 0, 1);
		if (capn_setp(cur, 0, nxt) != 0)
			return 3;
		cur = nxt;
	}
	if (capn_setp(cur, 0, root) != 0)
		return 3;
	c.decode_err = 0;
	out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
	if (out == NULL || strlen(out) != 386 || c.decode_err != 1) {
		fprintf(stderr, "len %zu err %d\n", out ? strlen(out) : 0, c.decode_err);
		free(out);
		capn_free(&c);
		return 1;
	}
	free(out);
	capn_free(&c);
	return 0;
}

static int stack_box2(void)
{
	struct capn_dyn_field df[2];
	struct capn_dyn_struct empty, box2;
	struct capn c;
	capn_ptr *nodes;
	capn_ptr *decoys;
	char *out;
	int k;

	zstruct(&empty, "Empty", 0, NULL, 0);
	empty.data_words = 1;
	zfield(&df[0], "decoy", CAPN_DYN_STRUCT);
	df[0].type.st = &empty;
	zfield(&df[1], "p", CAPN_DYN_STRUCT);
	df[1].offset = 1;
	df[1].type.st = &box2;
	zstruct(&box2, "Box2", 2, df, 2);
	nodes = (capn_ptr *)calloc(70, sizeof *nodes);
	decoys = (capn_ptr *)calloc(70, sizeof *decoys);
	if (nodes == NULL || decoys == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < 70; k++) {
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 2);
		decoys[k] = capn_new_struct(capn_root(&c).seg, 8, 0);
		if (capn_setp(nodes[k], 0, decoys[k]) != 0)
			return 3;
	}
	for (k = 0; k < 69; k++) {
		if (capn_setp(nodes[k], 1, nodes[k + 1]) != 0)
			return 3;
	}
	if (capn_setp(nodes[69], 1, nodes[0]) != 0)
		return 3;
	c.decode_err = 0;
	out = capn_dyn_to_json(&box2, nodes[0], CAPN_DYN_COMPACT);
	if (out == NULL || strlen(out) != 1090 || c.decode_err != 1) {
		free(out);
		capn_free(&c);
		free(nodes);
		free(decoys);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	free(decoys);
	return 0;
}

static int stack_group(void)
{
	struct capn_dyn_field inner, grp;
	struct capn_dyn_struct g, outer;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zfield(&inner, "p", CAPN_DYN_STRUCT);
	inner.type.st = &outer;
	zstruct(&g, "G", 1, &inner, 1);
	zfield(&grp, "g", CAPN_DYN_STRUCT);
	grp.is_group = 1;
	grp.type.st = &g;
	zstruct(&outer, "Outer", 1, &grp, 1);
	nodes = (capn_ptr *)calloc(70, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < 70; k++)
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
	for (k = 0; k < 69; k++) {
		if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0)
			return 3;
	}
	if (capn_setp(nodes[69], 0, nodes[0]) != 0)
		return 3;
	c.decode_err = 0;
	out = capn_dyn_to_json(&outer, nodes[0], CAPN_DYN_COMPACT);
	if (out == NULL || strlen(out) != 776 || c.decode_err != 1) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

static int stack_union(void)
{
	struct capn_dyn_field uf[3];
	struct capn_dyn_struct empty, u;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zstruct(&empty, "Empty", 0, NULL, 0);
	empty.data_words = 1;
	zfield(&uf[0], "decoy", CAPN_DYN_STRUCT);
	uf[0].type.st = &empty;
	zfield(&uf[1], "a", CAPN_DYN_STRUCT);
	uf[1].discriminant = 0;
	uf[1].offset = 1;
	uf[1].type.st = &u;
	zfield(&uf[2], "b", CAPN_DYN_STRUCT);
	uf[2].discriminant = 1;
	uf[2].offset = 2;
	uf[2].type.st = &u;
	zstruct(&u, "U2", 3, uf, 3);
	u.data_words = 1;
	u.union_count = 2;
	u.union_offset = 0;
	nodes = (capn_ptr *)calloc(70, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < 70; k++) {
		nodes[k] = capn_new_struct(capn_root(&c).seg, 8, 3);
		capn_write16(nodes[k], 0, 1);
		if (capn_setp(nodes[k], 0, capn_new_struct(nodes[k].seg, 8, 0)) != 0)
			return 3;
	}
	for (k = 0; k < 69; k++) {
		if (capn_setp(nodes[k], 2, nodes[k + 1]) != 0)
			return 3;
	}
	c.decode_err = 0;
	c.traversal_used = 0;
	out = capn_dyn_to_json(&u, nodes[0], CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
	if (out != NULL || c.decode_err != 1 || c.traversal_used != 3072) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	if (capn_setp(nodes[69], 2, nodes[0]) != 0) {
		capn_free(&c);
		free(nodes);
		return 3;
	}
	c.decode_err = 0;
	c.traversal_used = 0;
	out = capn_dyn_to_json(&u, nodes[0], CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
	if (out != NULL || c.decode_err != 1 || c.traversal_used != 3072) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

static int stack_plain_group(void)
{
	struct capn_dyn_field inner, grp;
	struct capn_dyn_struct g, outer;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zfield(&inner, "p", CAPN_DYN_STRUCT);
	inner.type.st = &outer;
	zstruct(&g, "G", 1, &inner, 1);
	zfield(&grp, "g", CAPN_DYN_STRUCT);
	grp.is_group = 1;
	grp.type.st = &g;
	zstruct(&outer, "Outer", 1, &grp, 1);
	nodes = (capn_ptr *)calloc(70, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < 70; k++)
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
	for (k = 0; k < 69; k++) {
		if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0)
			return 3;
	}
	if (capn_setp(nodes[69], 0, nodes[0]) != 0)
		return 3;
	c.decode_err = 0;
	out = capn_dyn_to_json(&outer, nodes[0], CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
	if (out == NULL || strlen(out) != 776 || c.decode_err != 1) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

static int stack_fork(void)
{
	struct capn_dyn_field lf, ff[2];
	struct capn_dyn_struct leaf, fork;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zfield(&lf, "n", CAPN_DYN_INT32);
	zstruct(&leaf, "Leaf", 0, &lf, 1);
	leaf.data_words = 1;
	zfield(&ff[0], "leaf", CAPN_DYN_STRUCT);
	ff[0].type.st = &leaf;
	zfield(&ff[1], "nxt", CAPN_DYN_STRUCT);
	ff[1].offset = 1;
	ff[1].type.st = &fork;
	zstruct(&fork, "Fork", 2, ff, 2);
	nodes = (capn_ptr *)calloc(70, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < 70; k++) {
		capn_ptr one;

		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 2);
		one = capn_new_struct(nodes[k].seg, 8, 0);
		capn_write32(one, 0, (uint32_t)k);
		if (capn_setp(nodes[k], 0, one) != 0)
			return 3;
	}
	for (k = 0; k < 69; k++) {
		if (capn_setp(nodes[k], 1, nodes[k + 1]) != 0)
			return 3;
	}
	if (capn_setp(nodes[69], 1, nodes[0]) != 0)
		return 3;
	c.decode_err = 0;
	out = capn_dyn_to_json(&fork, nodes[0], CAPN_DYN_COMPACT);
	if (out == NULL || strlen(out) != 1528 || c.decode_err != 1) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

static int stack_chain(void)
{
	struct capn_dyn_field bf;
	struct capn_dyn_struct box;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zfield(&bf, "p", CAPN_DYN_STRUCT);
	zstruct(&box, "Box", 1, &bf, 1);
	bf.type.st = &box;
	nodes = (capn_ptr *)calloc(2000, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < 2000; k++)
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
	for (k = 0; k < 1999; k++) {
		if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0)
			return 3;
	}
	c.decode_err = 0;
	out = capn_dyn_to_json(&box, nodes[0], CAPN_DYN_COMPACT);
	if (out == NULL || strlen(out) != 386 || c.decode_err != 1) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	c.decode_err = 0;
	out = capn_dyn_to_json(&box, nodes[0], 0);
	if (out == NULL || strlen(out) != 450 || c.decode_err != 1) {
		free(out);
		capn_free(&c);
		free(nodes);
		return 1;
	}
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

struct measure_job {
	int shape;
	int depth;
	int rc;
};

static int encode_chain(int depth, int flags)
{
	struct capn_dyn_field bf;
	struct capn_dyn_struct box;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zfield(&bf, "p", CAPN_DYN_STRUCT);
	zstruct(&box, "Box", 1, &bf, 1);
	bf.type.st = &box;
	nodes = (capn_ptr *)calloc((size_t)depth, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < depth; k++)
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
	for (k = 0; k + 1 < depth; k++) {
		if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0) {
			capn_free(&c);
			free(nodes);
			return 3;
		}
	}
	out = capn_dyn_to_json(&box, nodes[0], flags);
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

static int encode_group(int depth, int flags)
{
	struct capn_dyn_field inner, grp;
	struct capn_dyn_struct g, outer;
	struct capn c;
	capn_ptr *nodes;
	char *out;
	int k;

	zfield(&inner, "p", CAPN_DYN_STRUCT);
	inner.type.st = &outer;
	zstruct(&g, "G", 1, &inner, 1);
	zfield(&grp, "g", CAPN_DYN_STRUCT);
	grp.is_group = 1;
	grp.type.st = &g;
	zstruct(&outer, "Outer", 1, &grp, 1);
	nodes = (capn_ptr *)calloc((size_t)depth, sizeof *nodes);
	if (nodes == NULL)
		return 3;
	capn_init_malloc(&c);
	for (k = 0; k < depth; k++)
		nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
	for (k = 0; k + 1 < depth; k++) {
		if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0) {
			capn_free(&c);
			free(nodes);
			return 3;
		}
	}
	if (depth > 0 && capn_setp(nodes[depth - 1], 0, nodes[0]) != 0) {
		capn_free(&c);
		free(nodes);
		return 3;
	}
	out = capn_dyn_to_json(&outer, nodes[0], flags);
	free(out);
	capn_free(&c);
	free(nodes);
	return 0;
}

static void *measure_body(void *arg)
{
	struct measure_job *job = arg;

	switch (job->shape) {
	case 0:
		job->rc = encode_chain(job->depth, CAPN_DYN_COMPACT);
		break;
	case 1:
		job->rc = encode_chain(job->depth, 0);
		break;
	case 2:
		job->rc = encode_group(job->depth, CAPN_DYN_COMPACT);
		break;
	default:
		job->rc = encode_group(job->depth, 0);
		break;
	}
	return NULL;
}

static size_t paint_high(unsigned char *base, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (base[i] != 0xA5)
			break;
	}
	return n - i;
}

static int run_painted(int shape, int depth, size_t *hw)
{
	long page = sysconf(_SC_PAGESIZE);
	size_t bytes = PAINT_BYTES;
	void *mem = NULL;
	pthread_t th;
	pthread_attr_t at;
	struct measure_job job;
	int err;

	if (page < 1)
		return 2;
	bytes -= bytes % (size_t)page;
	if (posix_memalign(&mem, (size_t)page, bytes) != 0)
		return 2;
	memset(mem, 0xA5, bytes);
	job.shape = shape;
	job.depth = depth;
	job.rc = 2;
	if (pthread_attr_init(&at) != 0) {
		free(mem);
		return 2;
	}
	err = pthread_attr_setstack(&at, mem, bytes);
	if (err != 0) {
		pthread_attr_destroy(&at);
		free(mem);
		return 2;
	}
	err = pthread_create(&th, &at, measure_body, &job);
	pthread_attr_destroy(&at);
	if (err != 0) {
		free(mem);
		return 2;
	}
	if (pthread_join(th, NULL) != 0) {
		free(mem);
		return 2;
	}
	if (job.rc != 0) {
		free(mem);
		return job.rc;
	}
	*hw = paint_high((unsigned char *)mem, bytes);
	free(mem);
	if (*hw == 0 || *hw + (size_t)page >= bytes)
		return 2;
	return 0;
}

/* The self-check bound is 4096 bytes.
 * |g32 - 2*g16| must be at most that many bytes.
 * A bound of 1000 pages accepts a step of 4097. This check rejects it.
 * The paint records whole pages, so a measured row allows one host page. */
static int growth_within(long g16, long g32, long limit)
{
	long diff = g32 - 2L * g16;

	if (diff < 0)
		diff = -diff;
	return diff <= limit;
}

static int growth_within_page(long g16, long g32)
{
	return growth_within(g16, g32, 4096L);
}

static int check_linear(const char *name, size_t hw16, size_t hw32, size_t hw64)
{
	size_t page = (size_t)sysconf(_SC_PAGESIZE);
	size_t g16, g32;

	if (page == 0 || (page & (page - 1)) != 0) {
		fprintf(stderr, "%s page %zu\n", name, page);
		return 1;
	}
	if (hw32 <= hw16 || hw64 <= hw32) {
		fprintf(stderr, "%s marks %zu %zu %zu\n", name, hw16, hw32, hw64);
		return 1;
	}
	/* g16: sixteen steps, depth 16 to depth 32.
	 * g32: thirty-two steps, depth 32 to depth 64.
	 * The pass condition is |g32 - 2*g16| <= one host page. */
	g16 = hw32 - hw16;
	g32 = hw64 - hw32;
	if (!growth_within((long)g16, (long)g32, (long)page)) {
		fprintf(stderr, "%s growth %zu %zu page %zu\n", name, g16, g32, page);
		return 1;
	}
	return 0;
}

static int measure_shape(const char *name, int shape)
{
	size_t hw16 = 0, hw32 = 0, hw64 = 0;
	int rc;

	rc = run_painted(shape, 16, &hw16);
	if (rc != 0)
		return rc;
	rc = run_painted(shape, 32, &hw32);
	if (rc != 0)
		return rc;
	rc = run_painted(shape, 64, &hw64);
	if (rc != 0)
		return rc;
	return check_linear(name, hw16, hw32, hw64);
}

int main(void)
{
	/* A linear step of 100 then 200 passes.
	 * A step of 100 then 200+4097 fails.
	 * Widening 4096 to 4096*1000 lets the second step pass, and main returns 1. */
	if (!growth_within_page(100, 200))
		return 1;
	if (growth_within_page(100, 200 + 4097))
		return 1;
	if (stack_box() != 0)
		return 1;
	if (stack_box2() != 0)
		return 1;
	if (stack_group() != 0)
		return 1;
	if (stack_union() != 0)
		return 1;
	if (stack_plain_group() != 0)
		return 1;
	if (stack_fork() != 0)
		return 1;
	if (stack_chain() != 0)
		return 1;
	if (measure_shape("chain compact", 0) != 0)
		return 1;
	if (measure_shape("chain spaced", 1) != 0)
		return 1;
	if (measure_shape("group compact", 2) != 0)
		return 1;
	if (measure_shape("group spaced", 3) != 0)
		return 1;
	return 0;
}
