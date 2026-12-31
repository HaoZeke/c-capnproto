/* Allocation failures during JSON encode return no document.
 * decode_err is set. The message and its segments stay as they were,
 * apart from that flag. This test supplies the allocation interposer. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "capn-dyn.h"
#include "capnp_c.h"

static void (*oom_set)(int);
static int *oom_count;
static int *oom_tripped;
static int *oom_live;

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

struct segshot {
	struct capn_segment *seg;
	uint32_t id;
	size_t len;
	size_t cap;
	unsigned char *bytes;
};

struct shot {
	unsigned char capn[512];
	size_t capn_n;
	int nseg;
	struct segshot segs[8];
};

static int take_shot(struct capn *c, struct shot *s)
{
	struct capn_segment *seg;
	int n = 0;

	memset(s, 0, sizeof *s);
	s->capn_n = sizeof *c;
	if (s->capn_n > sizeof s->capn)
		return 1;
	memcpy(s->capn, c, s->capn_n);
	for (seg = c->seglist; seg != NULL; seg = seg->next) {
		if (n >= 8)
			return 1;
		s->segs[n].seg = seg;
		s->segs[n].id = seg->id;
		s->segs[n].len = seg->len;
		s->segs[n].cap = seg->cap;
		if (seg->data != NULL && seg->cap > 0) {
			s->segs[n].bytes = (unsigned char *) malloc(seg->cap);
			if (s->segs[n].bytes == NULL)
				return 1;
			memcpy(s->segs[n].bytes, seg->data, seg->cap);
		}
		n++;
	}
	s->nseg = n;
	return 0;
}

static void free_shot(struct shot *s)
{
	int i;

	for (i = 0; i < s->nseg; i++)
		free(s->segs[i].bytes);
}

static int same_shot(struct capn *c, const struct shot *saved, const char *tag,
                     int flags, int n)
{
	struct capn_segment *seg;
	unsigned char now[512];
	unsigned char was[512];
	int off;
	int i = 0;

	if (sizeof *c != saved->capn_n || sizeof *c > sizeof now)
		return 1;
	memcpy(now, c, sizeof *c);
	memcpy(was, saved->capn, sizeof *c);
	off = (int) offsetof(struct capn, decode_err);
	memset(now + off, 0, sizeof c->decode_err);
	memset(was + off, 0, sizeof c->decode_err);
	if (memcmp(now, was, sizeof *c) != 0) {
		int b;

		for (b = 0; b < (int) sizeof *c; b++) {
			if (now[b] != was[b]) {
				fprintf(stderr, "%s f=%d n=%d struct capn byte %d\n",
				        tag, flags, n, b);
				return 1;
			}
		}
	}
	for (seg = c->seglist; seg != NULL; seg = seg->next, i++) {
		if (i >= saved->nseg || seg != saved->segs[i].seg ||
		    seg->id != saved->segs[i].id || seg->len != saved->segs[i].len ||
		    seg->cap != saved->segs[i].cap) {
			fprintf(stderr, "%s f=%d n=%d segment %d changed\n", tag, flags, n, i);
			return 1;
		}
		if (saved->segs[i].bytes != NULL &&
		    memcmp(seg->data, saved->segs[i].bytes, seg->cap) != 0) {
			fprintf(stderr, "%s f=%d n=%d segment %d bytes\n", tag, flags, n, i);
			return 1;
		}
	}
	if (i != saved->nseg) {
		fprintf(stderr, "%s f=%d n=%d segment count %d\n", tag, flags, n, i);
		return 1;
	}
	return 0;
}

static void restore_shot(struct capn *c, const struct shot *saved)
{
	int i;

	memcpy(c, saved->capn, saved->capn_n);
	for (i = 0; i < saved->nseg; i++) {
		if (saved->segs[i].bytes != NULL)
			memcpy(saved->segs[i].seg->data, saved->segs[i].bytes,
			       saved->segs[i].cap);
	}
}

static int allocs_of(const struct capn_dyn_struct *s, capn_ptr root, int flags,
                     const struct shot *saved)
{
	struct capn *c = root.seg->capn;
	char *out;
	int n;

	restore_shot(c, saved);
	oom_set(1000000);
	out = capn_dyn_to_json(s, root, flags);
	free(out);
	n = *oom_count;
	oom_set(0);
	return n;
}

static int same_doc(const char *a, int aerr, const char *b, int berr)
{
	if (aerr != berr)
		return 1;
	if (a == NULL || b == NULL)
		return a != b;
	return strcmp(a, b) != 0;
}

static int sweep(const char *tag, const struct capn_dyn_struct *s, capn_ptr root,
                 int flags, const struct shot *saved)
{
	struct capn *c = root.seg->capn;
	char *clean;
	int clean_err;
	int total;
	int n;
	int bad = 0;
	unsigned char clean_capn[512];

	total = allocs_of(s, root, flags, saved);
	printf("%s f=%d allocs=%d\n", tag, flags, total);
	fflush(stdout);
	restore_shot(c, saved);
	oom_set(0);
	clean = capn_dyn_to_json(s, root, flags);
	clean_err = c->decode_err;
	if (sizeof *c > sizeof clean_capn)
		return 1;
	memcpy(clean_capn, c, sizeof *c);
	/* Index 1..total trips. Index total+1 is the next allocation.
	 * This shape leaves that allocation unused, so the document matches
	 * the clean encode. After a tripped failure the message is restored
	 * and encoded again. A finished encode charges traversal_used.
	 * That value matches the clean encode. */
	for (n = 1; n <= total + 1; n++) {
		char *out;
		char *again;
		int tripped;
		int err;
		int again_err;

		restore_shot(c, saved);
		oom_set(n);
		out = capn_dyn_to_json(s, root, flags);
		tripped = *oom_tripped;
		err = c->decode_err;
		oom_set(0);
		if (n <= total) {
			/* Reads charge traversal_used before a later allocation
			 * can fail. The finished encode is compared below.
			 * This image check puts that counter back so the rest
			 * of the session still has to match the pre-encode shot. */
			size_t trav = c->traversal_used;
			struct capn was;
			int shot_bad;

			memcpy(&was, saved->capn, sizeof was);
			c->traversal_used = was.traversal_used;
			shot_bad = same_shot(c, saved, tag, flags, n);
			c->traversal_used = trav;
			if (!tripped || out != NULL || err == 0 || shot_bad) {
				fprintf(stderr, "%s f=%d n=%d trip=%d out=%s err=%d\n",
				        tag, flags, n, tripped, out ? "set" : "NULL", err);
				bad = 1;
			}
		} else if (tripped) {
			size_t trav = c->traversal_used;
			struct capn was;
			int shot_bad;

			memcpy(&was, saved->capn, sizeof was);
			c->traversal_used = was.traversal_used;
			shot_bad = same_shot(c, saved, tag, flags, n);
			c->traversal_used = trav;
			if (out != NULL || err == 0 || shot_bad) {
				fprintf(stderr, "%s f=%d n=%d extra trip out=%s err=%d\n",
				        tag, flags, n, out ? "set" : "NULL", err);
				bad = 1;
			}
		} else {
			size_t trav = c->traversal_used;
			int derr = c->decode_err;
			int doc_bad = same_doc(out, err, clean, clean_err);
			int capn_bad = memcmp(c, clean_capn, sizeof *c) != 0;
			struct capn was;

			memcpy(&was, saved->capn, sizeof was);
			c->traversal_used = was.traversal_used;
			c->decode_err = was.decode_err;
			if (doc_bad || capn_bad || same_shot(c, saved, tag, flags, n)) {
				fprintf(stderr, "%s f=%d n=%d past-end mismatch err=%d clean=%d\n",
				        tag, flags, n, err, clean_err);
				bad = 1;
			}
			c->traversal_used = trav;
			c->decode_err = derr;
		}
		free(out);
		if (!tripped)
			continue;
		restore_shot(c, saved);
		oom_set(0);
		again = capn_dyn_to_json(s, root, flags);
		again_err = c->decode_err;
		oom_set(0);
		{
			size_t trav = c->traversal_used;
			int derr = c->decode_err;
			int doc_bad = same_doc(again, again_err, clean, clean_err);
			int capn_bad = memcmp(c, clean_capn, sizeof *c) != 0;
			struct capn was;

			memcpy(&was, saved->capn, sizeof was);
			c->traversal_used = was.traversal_used;
			c->decode_err = was.decode_err;
			if (doc_bad || capn_bad || same_shot(c, saved, tag, flags, n)) {
				fprintf(stderr, "%s f=%d n=%d second encode err=%d clean=%d\n",
				        tag, flags, n, again_err, clean_err);
				bad = 1;
			}
			c->traversal_used = trav;
			c->decode_err = derr;
		}
		free(again);
	}
	free(clean);
	return bad;
}

static int sweep_all(const char *tag, const struct capn_dyn_struct *s, struct capn *c,
                     capn_ptr root)
{
	struct shot saved;
	int flags;
	int bad = 0;

	if (take_shot(c, &saved)) {
		fprintf(stderr, "%s snapshot failed\n", tag);
		return 1;
	}
	for (flags = 0; flags < 4; flags++)
		bad |= sweep(tag, s, root, flags, &saved);
	free_shot(&saved);
	return bad;
}

/* Two distinct field names force the decode name table. Failing that
 * allocation is fill_struct's c < 0 path: message "out of memory"
 * and offset -1. Two fields that share a name, with the allocator
 * left alone, stay "duplicate JSON key". */
static int decode_oom(void)
{
	struct capn_dyn_field f[2], same[2];
	struct capn_dyn_struct box, clash;
	struct capn c;
	struct capn_dyn_error err;
	capn_ptr st;
	const char *json = "{\"a\":1,\"b\":2}";
	const char *dup = "{\"a\":1}";
	int total;
	int n;
	int saw = 0;
	int rc;

	zfield(&f[0], "a", CAPN_DYN_INT32);
	zfield(&f[1], "b", CAPN_DYN_INT32);
	f[1].offset = 1;
	zstruct(&box, "Box", 0, f, 2);
	box.data_words = 1;
	zfield(&same[0], "a", CAPN_DYN_INT32);
	zfield(&same[1], "a", CAPN_DYN_INT32);
	same[1].offset = 1;
	zstruct(&clash, "Clash", 0, same, 2);
	clash.data_words = 1;
	capn_init_malloc(&c);
	oom_set(0);
	memset(&err, 0, sizeof err);
	rc = capn_dyn_from_json(&box, json, strlen(json), capn_root(&c).seg, &st, &err);
	if (rc != 0) {
		fprintf(stderr, "decode clean %s\n", err.message);
		capn_free(&c);
		return 1;
	}
	capn_free(&c);
	capn_init_malloc(&c);
	oom_set(1000000);
	rc = capn_dyn_from_json(&box, json, strlen(json), capn_root(&c).seg, &st, &err);
	total = *oom_count;
	oom_set(0);
	capn_free(&c);
	if (rc != 0) {
		fprintf(stderr, "decode count %s\n", err.message);
		return 1;
	}
	printf("decode f=json allocs=%d\n", total);
	fflush(stdout);
	if (total < 1)
		return 1;
	for (n = 1; n <= total; n++) {
		capn_init_malloc(&c);
		oom_set(n);
		memset(&err, 0, sizeof err);
		rc = capn_dyn_from_json(&box, json, strlen(json), capn_root(&c).seg, &st, &err);
		if (!*oom_tripped || rc == 0) {
			fprintf(stderr, "decode n=%d trip=%d rc=%d\n", n, *oom_tripped, rc);
			oom_set(0);
			capn_free(&c);
			return 1;
		}
		if (strcmp(err.message, "duplicate JSON key") == 0) {
			fprintf(stderr, "decode n=%d clash\n", n);
			oom_set(0);
			capn_free(&c);
			return 1;
		}
		if (strcmp(err.message, "out of memory") == 0 && err.offset == -1)
			saw = 1;
		oom_set(0);
		capn_free(&c);
	}
	capn_init_malloc(&c);
	oom_set(0);
	memset(&err, 0, sizeof err);
	rc = capn_dyn_from_json(&clash, dup, strlen(dup), capn_root(&c).seg, &st, &err);
	capn_free(&c);
	if (rc == 0 || strcmp(err.message, "duplicate JSON key") != 0) {
		fprintf(stderr, "decode dup rc=%d msg=%s\n", rc, err.message);
		return 1;
	}
	if (!saw) {
		fprintf(stderr, "decode missing fill out of memory\n");
		return 1;
	}
	printf("decode oom offset=-1\n");
	return 0;
}

/* A decoded length that fills the string buffer asks for one more byte
 * for the NUL. Failing that realloc has to free the buffer. 32 and 64
 * are the sizes that sit on the buffer's doubling boundary. */
static int live_doc(const struct capn_dyn_struct *s, const char *doc, int json,
                    const char *tag)
{
	struct capn c;
	struct capn_dyn_error err;
	capn_ptr st;
	int base;
	int total;
	int n;
	int rc;

	if (oom_live == NULL)
		return 1;
	base = *oom_live;
	capn_init_malloc(&c);
	oom_set(1000000);
	memset(&err, 0, sizeof err);
	if (json)
		rc = capn_dyn_from_json(s, doc, strlen(doc), capn_root(&c).seg, &st, &err);
	else
		rc = capn_dyn_from_text(s, doc, strlen(doc), capn_root(&c).seg, &st, &err);
	total = *oom_count;
	oom_set(0);
	capn_free(&c);
	if (rc != 0 || *oom_live != base) {
		fprintf(stderr, "%s clean rc=%d live=%d base=%d msg=%s\n",
		        tag, rc, *oom_live, base, err.message);
		return 1;
	}
	if (total < 1)
		return 1;
	for (n = 1; n <= total; n++) {
		int live;

		capn_init_malloc(&c);
		oom_set(n);
		memset(&err, 0, sizeof err);
		if (json)
			rc = capn_dyn_from_json(s, doc, strlen(doc), capn_root(&c).seg, &st, &err);
		else
			rc = capn_dyn_from_text(s, doc, strlen(doc), capn_root(&c).seg, &st, &err);
		oom_set(0);
		capn_free(&c);
		live = *oom_live;
		if (live != base) {
			fprintf(stderr, "%s n=%d rc=%d live=%d base=%d msg=%s\n",
			        tag, n, rc, live, base, err.message);
			return 1;
		}
	}
	printf("%s live allocs=%d\n", tag, total);
	return 0;
}

static int nul_live(void)
{
	struct capn_dyn_field textf, dataf;
	struct capn_dyn_struct text, data;
	char hex[65];
	char doc[80];
	char json[48];
	const char *thirty = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	int i;
	int bad = 0;

	zfield(&textf, "t", CAPN_DYN_TEXT);
	zstruct(&text, "Text", 1, &textf, 1);
	snprintf(json, sizeof json, "{\"t\":\"%s\"}", thirty);
	bad |= live_doc(&text, json, 1, "nul32");
	zfield(&dataf, "d", CAPN_DYN_DATA);
	zstruct(&data, "Data", 1, &dataf, 1);
	for (i = 0; i < 32; i++) {
		hex[i * 2] = 'a';
		hex[i * 2 + 1] = 'b';
	}
	hex[64] = 0;
	snprintf(doc, sizeof doc, "(d = 0x\"%s\")", hex);
	bad |= live_doc(&data, doc, 0, "nulhex32");
	return bad;
}

int main(void)
{
	struct capn_dyn_field f[2], oneb, kids[2], flatf[12], outerf;
	struct capn_dyn_struct box, one, two, flat, outer;
	struct capn_dyn_field nestf[12][3];
	struct capn_dyn_struct nest[12];
	struct capn c;
	capn_ptr root, c1, c2, nodes[40];
	char names[12][4];
	int bad = 0;
	int i;

	oom_set = (void (*)(int)) dlsym(RTLD_DEFAULT, "oom_set");
	oom_count = (int *) dlsym(RTLD_DEFAULT, "oom_count");
	oom_tripped = (int *) dlsym(RTLD_DEFAULT, "oom_tripped");
	oom_live = (int *) dlsym(RTLD_DEFAULT, "oom_live");
	if (oom_set == NULL || oom_count == NULL || oom_tripped == NULL ||
	    oom_live == NULL) {
		fprintf(stderr, "oom interposer missing\n");
		return 2;
	}

	zfield(&f[0], "k", CAPN_DYN_INT32);
	zfield(&f[1], "p", CAPN_DYN_STRUCT);
	zstruct(&box, "Box", 1, f, 2);
	box.data_words = 1;
	f[1].type.st = &box;

	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 8, 1);
	capn_write32(root, 0, 3);
	bad |= sweep_all("box", &box, &c, root);
	capn_free(&c);

	zfield(&oneb, "b", CAPN_DYN_INT32);
	zstruct(&one, "One", 0, &oneb, 1);
	one.data_words = 1;
	zfield(&kids[0], "c1", CAPN_DYN_STRUCT);
	kids[0].type.st = &one;
	kids[0].json_flatten = 1;
	kids[0].json_prefix = "a";
	zfield(&kids[1], "c2", CAPN_DYN_STRUCT);
	kids[1].type.st = &one;
	kids[1].json_flatten = 1;
	kids[1].json_prefix = "a";
	kids[1].offset = 1;
	zstruct(&two, "Two", 2, kids, 2);
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 0, 2);
	c1 = capn_new_struct(root.seg, 8, 0);
	c2 = capn_new_struct(root.seg, 8, 0);
	capn_write32(c1, 0, 9);
	capn_write32(c2, 0, 4);
	capn_setp(root, 0, c1);
	capn_setp(root, 1, c2);
	bad |= sweep_all("names", &two, &c, root);
	capn_free(&c);

	for (i = 0; i < 12; i++) {
		names[i][0] = 'f';
		names[i][1] = (char) ('a' + i);
		names[i][2] = '\0';
		zfield(&flatf[i], names[i], CAPN_DYN_INT32);
		flatf[i].offset = (uint32_t) i;
		flatf[i].default_bits = (uint64_t) (i + 1);
	}
	zstruct(&flat, "Flat", 0, flatf, 12);
	flat.data_words = 6;
	zfield(&outerf, "g", CAPN_DYN_STRUCT);
	outerf.is_group = 1;
	outerf.type.st = &flat;
	outerf.json_flatten = 1;
	outerf.json_prefix = "pre";
	zstruct(&outer, "Outer", 0, &outerf, 1);
	outer.data_words = 6;
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 48, 0);
	bad |= sweep_all("blobs", &outer, &c, root);
	capn_free(&c);

	zfield(&nestf[0][0], "v", CAPN_DYN_INT32);
	nestf[0][0].default_bits = 0;
	zstruct(&nest[0], "T0", 0, &nestf[0][0], 1);
	nest[0].data_words = 1;
	for (i = 1; i < 12; i++) {
		zfield(&nestf[i][0], "v", CAPN_DYN_INT32);
		nestf[i][0].default_bits = (uint64_t) i;
		zfield(&nestf[i][1], "c", CAPN_DYN_STRUCT);
		nestf[i][1].type.st = &nest[i - 1];
		nestf[i][1].discriminant = 0;
		zfield(&nestf[i][2], "z", CAPN_DYN_VOID);
		nestf[i][2].discriminant = 1;
		zstruct(&nest[i], "Tn", 1, nestf[i], 3);
		nest[i].data_words = 1;
		nest[i].union_count = 2;
	}
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 8, 1);
	bad |= sweep_all("zeros", &nest[11], &c, root);
	capn_free(&c);

	f[1].json_flatten = 0;
	f[1].type.st = &box;
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 8, 1);
	capn_write32(root, 0, 3);
	capn_setp(root, 0, root);
	bad |= sweep_all("self", &box, &c, root);
	capn_free(&c);

	capn_init_malloc(&c);
	for (i = 0; i < 40; i++) {
		nodes[i] = capn_new_struct(capn_root(&c).seg, 8, 1);
		capn_write32(nodes[i], 0, (uint32_t) i);
	}
	for (i = 0; i < 39; i++)
		capn_setp(nodes[i], 0, nodes[i + 1]);
	bad |= sweep_all("chain", &box, &c, nodes[0]);
	capn_free(&c);

	{
		enum { N = 65 };
		struct capn_dyn_field wf[N];
		struct capn_dyn_struct wide;
		char nm[N][8];

		for (i = 0; i < N; i++) {
			nm[i][0] = 'f';
			nm[i][1] = (char) ('0' + (i / 10));
			nm[i][2] = (char) ('0' + (i % 10));
			nm[i][3] = '\0';
			zfield(&wf[i], nm[i], CAPN_DYN_INT32);
			wf[i].offset = (uint32_t) i;
		}
		zstruct(&wide, "Wide", 0, wf, N);
		wide.data_words = (uint16_t) ((N + 1) / 2);
		capn_init_malloc(&c);
		root = capn_new_struct(capn_root(&c).seg, wide.data_words * 8, 0);
		bad |= sweep_all("names65", &wide, &c, root);
		capn_free(&c);
	}

	bad |= decode_oom();
	bad |= nul_live();
	return bad ? 1 : 0;
}
