#define _POSIX_C_SOURCE 200809L
#include "capn-dyn.h"
#include "json-types.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

/* The link element type outlives the shape block. A block-scoped
 * local is dead at capn_dyn_to_json, and clang -O2 then encodes a
 * null element instead of the chain. */
static struct capn_dyn_type link_elem_type;

static unsigned fnv(const char *s)
{
	unsigned h = 2166136261u;
	for (; s && *s; s++) {
		h ^= (unsigned char) *s;
		h *= 16777619u;
	}
	return h;
}

static void status(void)
{
	FILE *fp = fopen("/proc/self/status", "r");
	char line[256];
	long anon = -1, stk = -1;

	if (fp == NULL)
		return;
	while (fgets(line, sizeof line, fp)) {
		if (!strncmp(line, "RssAnon:", 8))
			sscanf(line + 8, " %ld", &anon);
		else if (!strncmp(line, "VmStk:", 6))
			sscanf(line + 6, " %ld", &stk);
	}
	fclose(fp);
	printf("STAT %ld %ld\n", anon, stk);
}

static capn_ptr chain(struct capn_segment *seg, int n, int words, int ptrs, int cycle)
{
	capn_ptr *nodes = calloc((size_t) n, sizeof *nodes);
	int i;

	if (nodes == NULL) {
		capn_ptr none;
		memset(&none, 0, sizeof none);
		return none;
	}
	for (i = 0; i < n; i++)
		nodes[i] = capn_new_struct(seg, words, ptrs);
	for (i = 0; i < n - 1; i++)
		capn_setp(nodes[i], ptrs > 1 ? 1 : 0, nodes[i + 1]);
	if (cycle)
		capn_setp(nodes[n - 1], ptrs > 1 ? 1 : 0, nodes[0]);
	return nodes[0];
}

/* 1 when a flatten edge reaches a type already on this walk
 * through another type. An immediate self-edge is a different
 * class and stays 0. The caller prints the mark. The shape name
 * is not the class. */
static int flatten_back(const struct capn_dyn_struct *s,
                        const struct capn_dyn_struct **stack, int n,
                        const struct capn_dyn_struct **seen, int *sn)
{
	int i, k;

	if (s == NULL)
		return 0;
	for (k = 0; k < n; k++) {
		if (stack[k] == s)
			return k + 1 == n ? 0 : 1;
	}
	for (k = 0; k < *sn; k++) {
		if (seen[k] == s)
			return 0;
	}
	if (n >= 64 || *sn >= 128)
		return 0;
	stack[n] = s;
	seen[(*sn)++] = s;
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];

		if (!f->json_flatten || f->type.kind != CAPN_DYN_STRUCT)
			continue;
		if (flatten_back(f->type.st, stack, n + 1, seen, sn))
			return 1;
	}
	return 0;
}

static int schema_flatten_back(const struct capn_dyn_struct *root)
{
	const struct capn_dyn_struct *stack[64];
	const struct capn_dyn_struct *seen[128];
	int sn = 0;

	return flatten_back(root, stack, 0, seen, &sn);
}

int main(int argc, char **argv)
{
	const char *shape = argc > 1 ? argv[1] : "box90";
	int depth = argc > 2 ? atoi(argv[2]) : 70;
	int pretty = argc > 3 ? atoi(argv[3]) : 0;
	struct capn_dyn_field f, inner, grp, ff[2], lf, ef[2], wf[2];
	struct capn_dyn_struct s, g, leaf, elem, wrap, empty;
	struct capn_dyn_type et;
	struct capn c;
	capn_ptr root;
	memset(&root, 0, sizeof root);
	char *out;
	int flags = pretty == 2 ? (CAPN_DYN_COMPACT | CAPN_DYN_PLAIN)
		: pretty == 3 ? CAPN_DYN_PLAIN
		: pretty ? 0 : CAPN_DYN_COMPACT;
	const struct capn_dyn_struct *schema = &s;
	void (*enter)(void);
	void (*leave)(void);
	int i;

	if (depth < 1)
		depth = 1;
	/* The peak hook answers the first calloc from a small boot buffer.
	 * A plain malloc/free pair is removed, so the byte is stored. */
	{
		volatile char *keep = (volatile char *) malloc(64);
		if (keep != NULL)
			keep[0] = 1;
		free((void *) keep);
	}
	capn_init_malloc(&c);
	if (strcmp(shape, "gouter") == 0) {
		zf(&inner, "p", CAPN_DYN_STRUCT);
		inner.type.st = &s;
		zs(&g, "G", 0, 1, &inner, 1);
		zf(&grp, "g", CAPN_DYN_STRUCT);
		grp.is_group = 1;
		grp.type.st = &g;
		zs(&s, "Outer", 0, 1, &grp, 1);
		root = chain(capn_root(&c).seg, depth, 0, 1, 1);
	} else if (strcmp(shape, "gdecoy") == 0) {
		zf(&inner, "p", CAPN_DYN_STRUCT);
		inner.offset = 1;
		inner.type.st = &s;
		zs(&g, "G", 0, 2, &inner, 1);
		zf(&ff[0], "decoy", CAPN_DYN_STRUCT);
		zs(&empty, "Empty", 1, 0, NULL, 0);
		ff[0].type.st = &empty;
		zf(&ff[1], "g", CAPN_DYN_STRUCT);
		ff[1].is_group = 1;
		ff[1].type.st = &g;
		zs(&s, "GDecoy", 0, 2, ff, 2);
		root = chain(capn_root(&c).seg, depth, 0, 2, 1);
		for (i = 0; i < depth; i++) {
			capn_ptr node = root;
			int k;
			for (k = 0; k < i; k++)
				node = capn_getp(node, 1, 0);
			capn_setp(node, 0, capn_new_struct(root.seg, 8, 0));
		}
	} else if (strcmp(shape, "gnest") == 0) {
		/* These structs point at each other. clang -O2 reuses their
		 * stack slots before the encode call. Static storage stays. */
		static struct capn_dyn_field midf, inner_f, grp_f;
		static struct capn_dyn_struct mid, gstat, nest;
		zf(&inner_f, "p", CAPN_DYN_STRUCT);
		inner_f.type.st = &nest;
		zs(&gstat, "Inner", 0, 1, &inner_f, 1);
		zf(&midf, "m", CAPN_DYN_STRUCT);
		midf.is_group = 1;
		midf.type.st = &gstat;
		zs(&mid, "Mid", 0, 1, &midf, 1);
		zf(&grp_f, "g", CAPN_DYN_STRUCT);
		grp_f.is_group = 1;
		grp_f.type.st = &mid;
		zs(&nest, "Nest", 0, 1, &grp_f, 1);
		schema = &nest;
		root = chain(capn_root(&c).seg, depth, 0, 1, 1);
	} else if (strcmp(shape, "gptr") == 0) {
		zf(&f, "p", CAPN_DYN_STRUCT);
		f.type.st = &s;
		zs(&s, "Ptr", 0, 1, &f, 1);
		root = chain(capn_root(&c).seg, depth, 0, 1, 1);
	} else if (strcmp(shape, "fork") == 0) {
		zf(&lf, "n", CAPN_DYN_INT32);
		zs(&leaf, "Leaf", 1, 0, &lf, 1);
		zf(&ff[0], "leaf", CAPN_DYN_STRUCT);
		ff[0].type.st = &leaf;
		zf(&ff[1], "nxt", CAPN_DYN_STRUCT);
		ff[1].offset = 1;
		ff[1].type.st = &s;
		zs(&s, "Fork", 0, 2, ff, 2);
		root = chain(capn_root(&c).seg, depth, 0, 2, 1);
		for (i = 0; i < depth; i++) {
			capn_ptr node = root, kid;
			int k;
			for (k = 0; k < i; k++)
				node = capn_getp(node, 1, 0);
			kid = capn_new_struct(root.seg, 8, 0);
			capn_write32(kid, 0, (uint32_t) i);
			capn_setp(node, 0, kid);
		}
	} else if (strcmp(shape, "box2") == 0) {
		zf(&ff[0], "decoy", CAPN_DYN_STRUCT);
		zs(&empty, "Empty", 1, 0, NULL, 0);
		ff[0].type.st = &empty;
		zf(&ff[1], "p", CAPN_DYN_STRUCT);
		ff[1].offset = 1;
		ff[1].type.st = &s;
		zs(&s, "Box2", 0, 2, ff, 2);
		root = chain(capn_root(&c).seg, depth, 0, 2, 1);
		for (i = 0; i < depth; i++) {
			capn_ptr node = root;
			int k;
			for (k = 0; k < i; k++)
				node = capn_getp(node, 1, 0);
			capn_setp(node, 0, capn_new_struct(root.seg, 8, 0));
		}
	} else if (strcmp(shape, "twin") == 0) {
		zf(&ff[0], "a", CAPN_DYN_STRUCT);
		ff[0].type.st = &s;
		zf(&ff[1], "b", CAPN_DYN_STRUCT);
		ff[1].offset = 1;
		ff[1].type.st = &s;
		zs(&s, "Twin", 0, 2, ff, 2);
		root = chain(capn_root(&c).seg, depth, 0, 2, 1);
		for (i = 0; i < depth; i++) {
			capn_ptr node = root;
			int k;
			for (k = 0; k < i; k++)
				node = capn_getp(node, 1, 0);
			capn_setp(node, 0, capn_new_struct(root.seg, 0, 0));
		}
	} else if (strcmp(shape, "nodek") == 0) {
		zf(&ff[0], "k", CAPN_DYN_INT32);
		zf(&ff[1], "child", CAPN_DYN_STRUCT);
		ff[1].type.st = &s;
		zs(&s, "Node", 1, 1, ff, 2);
		{
			capn_ptr *nodes = calloc((size_t) depth, sizeof *nodes);
			int k;
			for (k = 0; k < depth; k++) {
				nodes[k] = capn_new_struct(capn_root(&c).seg, 8, 1);
				capn_write32(nodes[k], 0, (uint32_t) (k + 1));
			}
			for (k = 0; k < depth; k++)
				capn_setp(nodes[k], 0, nodes[(k + 1) % depth]);
			root = nodes[0];
			free(nodes);
		}
	} else if (strcmp(shape, "widef") == 0) {
		static struct capn_dyn_field wfs[1024];
		static char names[1023][8];
		static struct capn_dyn_struct wide;
		zf(&wfs[0], "f0", CAPN_DYN_UINT32);
		for (i = 0; i < 1023; i++) {
			snprintf(names[i], sizeof names[i], "f%d", i);
			zf(&wfs[i], names[i], CAPN_DYN_UINT32);
			wfs[i].offset = (uint32_t) i;
		}
		zf(&wfs[1023], "p", CAPN_DYN_STRUCT);
		zs(&wide, "Wide", 512, 1, wfs, 1024);
		wfs[1023].type.st = &wide;
		schema = &wide;
		root = capn_new_struct(capn_root(&c).seg, 4096, 1);
		capn_setp(root, 0, root);
	} else if (strcmp(shape, "u2") == 0) {
		static struct capn_dyn_field bf[3];
		static struct capn_dyn_struct us, uempty;
		zf(&bf[0], "decoy", CAPN_DYN_STRUCT);
		zs(&uempty, "Empty", 1, 0, NULL, 0);
		bf[0].type.st = &uempty;
		zf(&bf[1], "a", CAPN_DYN_STRUCT);
		bf[1].discriminant = 0;
		bf[1].offset = 1;
		bf[1].type.st = &us;
		zf(&bf[2], "b", CAPN_DYN_STRUCT);
		bf[2].discriminant = 1;
		bf[2].offset = 2;
		bf[2].type.st = &us;
		zs(&us, "U2", 0, 3, bf, 3);
		us.data_words = 1;
		us.union_count = 2;
		us.union_offset = 0;
		schema = &us;
		{
			capn_ptr *nodes = calloc((size_t) depth, sizeof *nodes);
			int k;
			for (k = 0; k < depth; k++)
				nodes[k] = capn_new_struct(capn_root(&c).seg, 8, 3);
			for (k = 0; k < depth; k++) {
				capn_write16(nodes[k], 0, 1);
				capn_setp(nodes[k], 0, capn_new_struct(nodes[0].seg, 8, 0));
				capn_setp(nodes[k], 2, nodes[(k + 1) % depth]);
			}
			root = nodes[0];
			free(nodes);
		}
	} else if (strcmp(shape, "wide") == 0) {
		int n = 200000;
		capn_ptr blob;
		zf(&f, "d", CAPN_DYN_DATA);
		zs(&s, "Wide", 0, 1, &f, 1);
		root = capn_new_struct(capn_root(&c).seg, 0, 1);
		blob = capn_new_list(root.seg, n, 1, 0);
		if (blob.data != NULL)
			memset(blob.data, 1, (size_t) n);
		capn_setp(root, 0, blob);
	} else if (strcmp(shape, "link") == 0) {
		zf(&ef[0], "k", CAPN_DYN_INT32);
		zf(&ef[1], "nxt", CAPN_DYN_LIST);
		zs(&elem, "Link", 1, 1, ef, 2);
		memset(&link_elem_type, 0, sizeof link_elem_type);
		link_elem_type.kind = CAPN_DYN_STRUCT;
		link_elem_type.st = &elem;
		ef[1].type.elem = &link_elem_type;
		schema = &elem;
		root = capn_new_struct(capn_root(&c).seg, 8, 1);
		capn_write32(root, 0, 1);
		{
			capn_ptr prev = root;
			for (i = 2; i <= depth; i++) {
				capn_ptr list = capn_new_struct_list(prev.seg, 1, 8, 1);
				capn_ptr el = capn_getp(list, 0, 0);
				if (el.type == CAPN_NULL)
					return 3;
				capn_write32(el, 0, (uint32_t) i);
				if (capn_setp(prev, 0, list) != 0)
					return 3;
				prev = el;
			}
		}
	} else if (strcmp(shape, "boxc") == 0) {
		zf(&f, "p", CAPN_DYN_STRUCT);
		f.type.st = &s;
		zs(&s, "Box", 0, 1, &f, 1);
		root = chain(capn_root(&c).seg, depth, 0, 1, 1);
	} else if (strcmp(shape, "linkw") == 0) {
		zf(&ef[0], "k", CAPN_DYN_INT32);
		zf(&ef[1], "nxt", CAPN_DYN_LIST);
		zs(&elem, "Link", 1, 1, ef, 2);
		memset(&link_elem_type, 0, sizeof link_elem_type);
		link_elem_type.kind = CAPN_DYN_STRUCT;
		link_elem_type.st = &elem;
		ef[1].type.elem = &link_elem_type;
		schema = &elem;
		root = capn_new_struct(capn_root(&c).seg, 8, 1);
		capn_write32(root, 0, 1);
		{
			capn_ptr prev = root;
			for (i = 2; i <= depth; i++) {
				capn_ptr list = capn_new_struct_list(prev.seg, 1, 8, 1);
				capn_ptr el = capn_getp(list, 0, 0);
				if (el.type == CAPN_NULL)
					return 3;
				capn_write32(el, 0, (uint32_t) i);
				if (capn_setp(prev, 0, list) != 0)
					return 3;
				prev = el;
			}
		}
		root.nesting_valid = 1;
		root.nesting = 63;
	} else if (strcmp(shape, "segs") == 0) {
		capn_ptr *nodes;
		int k;

		zf(&f, "p", CAPN_DYN_STRUCT);
		f.type.st = &s;
		zs(&s, "Box", 0, 1, &f, 1);
		nodes = (capn_ptr *) calloc((size_t) depth, sizeof *nodes);
		if (nodes == NULL)
			return 3;
		for (k = 0; k < depth; k++) {
			struct capn_segment *seg;
			int sz = 64 + (int) sizeof(struct capn_segment);

			seg = (struct capn_segment *) calloc(1, (size_t) sz);
			if (seg == NULL)
				return 3;
			seg->data = (char *) (seg + 1);
			seg->cap = (size_t) sz - sizeof *seg;
			seg->user = seg;
			capn_append_segment(&c, seg);
			nodes[k] = capn_new_struct(seg, 0, 1);
			if (nodes[k].type == CAPN_NULL)
				return 3;
		}
		for (k = 0; k < depth - 1; k++) {
			if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0)
				return 3;
		}
		if (capn_setp(nodes[depth - 1], 0, nodes[0]) != 0)
			return 3;
		root = nodes[0];
		free(nodes);
	} else if (strcmp(shape, "linkrev") == 0) {
		zf(&ef[0], "nxt", CAPN_DYN_LIST);
		zf(&ef[1], "k", CAPN_DYN_INT32);
		zs(&elem, "LinkRev", 1, 1, ef, 2);
		memset(&link_elem_type, 0, sizeof link_elem_type);
		link_elem_type.kind = CAPN_DYN_STRUCT;
		link_elem_type.st = &elem;
		ef[0].type.elem = &link_elem_type;
		schema = &elem;
		root = capn_new_struct(capn_root(&c).seg, 8, 1);
		capn_write32(root, 0, 1);
		{
			capn_ptr prev = root;
			for (i = 2; i <= depth; i++) {
				capn_ptr list = capn_new_struct_list(prev.seg, 1, 8, 1);
				capn_ptr el = capn_getp(list, 0, 0);
				if (el.type == CAPN_NULL)
					return 3;
				capn_write32(el, 0, (uint32_t) i);
				if (capn_setp(prev, 0, list) != 0)
					return 3;
				prev = el;
			}
		}
	} else if (strcmp(shape, "linkpair") == 0) {
		zf(&ef[0], "k", CAPN_DYN_INT32);
		zf(&ef[1], "nxt", CAPN_DYN_LIST);
		zs(&elem, "Link", 1, 1, ef, 2);
		memset(&link_elem_type, 0, sizeof link_elem_type);
		link_elem_type.kind = CAPN_DYN_STRUCT;
		link_elem_type.st = &elem;
		ef[1].type.elem = &link_elem_type;
		schema = &elem;
		root = capn_new_struct(capn_root(&c).seg, 8, 1);
		capn_write32(root, 0, 1);
		{
			capn_ptr prev = root;
			for (i = 2; i <= depth; i++) {
				capn_ptr list = capn_new_struct_list(prev.seg, 2, 8, 1);
				capn_ptr el0 = capn_getp(list, 0, 0);
				capn_ptr el1 = capn_getp(list, 1, 0);
				if (el0.type == CAPN_NULL || el1.type == CAPN_NULL)
					return 3;
				capn_write32(el0, 0, (uint32_t) i);
				capn_write32(el1, 0, 0);
				if (capn_setp(prev, 0, list) != 0)
					return 3;
				prev = el0;
			}
		}
	} else if (strcmp(shape, "link2") == 0) {
		static struct capn_dyn_field l2[3];
		zf(&l2[0], "k", CAPN_DYN_INT32);
		zf(&l2[1], "m", CAPN_DYN_INT32);
		l2[1].offset = 1;
		zf(&l2[2], "nxt", CAPN_DYN_LIST);
		zs(&elem, "Link2", 2, 1, l2, 3);
		memset(&link_elem_type, 0, sizeof link_elem_type);
		link_elem_type.kind = CAPN_DYN_STRUCT;
		link_elem_type.st = &elem;
		l2[2].type.elem = &link_elem_type;
		schema = &elem;
		root = capn_new_struct(capn_root(&c).seg, 16, 1);
		capn_write32(root, 0, 1);
		capn_write32(root, 4, 7);
		{
			capn_ptr prev = root;
			for (i = 2; i <= depth; i++) {
				capn_ptr list = capn_new_struct_list(prev.seg, 1, 16, 1);
				capn_ptr el = capn_getp(list, 0, 0);
				if (el.type == CAPN_NULL)
					return 3;
				capn_write32(el, 0, (uint32_t) i);
				capn_write32(el, 4, 7);
				if (capn_setp(prev, 0, list) != 0)
					return 3;
				prev = el;
			}
		}
	} else if (strcmp(shape, "mbox") == 0) {
		zf(&ef[0], "k", CAPN_DYN_INT32);
		zf(&ef[1], "p", CAPN_DYN_STRUCT);
		ef[1].type.st = &elem;
		zs(&elem, "MBox", 1, 1, ef, 2);
		schema = &elem;
		root = capn_new_struct(capn_root(&c).seg, 8, 1);
		capn_write32(root, 0, 1);
		{
			capn_ptr prev = root;
			for (i = 2; i <= depth; i++) {
				capn_ptr nx = capn_new_struct(prev.seg, 8, 1);
				if (nx.type == CAPN_NULL)
					return 3;
				capn_write32(nx, 0, (uint32_t) i);
				if (capn_setp(prev, 0, nx) != 0)
					return 3;
				prev = nx;
			}
		}
	} else if (strcmp(shape, "chain") == 0 || strcmp(shape, "box") == 0 ||
	           strcmp(shape, "node") == 0) {
		zf(&f, "p", CAPN_DYN_STRUCT);
		f.type.st = &s;
		zs(&s, "Box", 0, 1, &f, 1);
		root = chain(capn_root(&c).seg, depth, 0, 1, 0);
	} else if (strcmp(shape, "wrap") == 0) {
		zf(&ef[0], "k", CAPN_DYN_INT32);
		zf(&ef[1], "p", CAPN_DYN_STRUCT);
		ef[1].type.st = &elem;
		zs(&elem, "Elem", 1, 1, ef, 2);
		memset(&et, 0, sizeof et);
		et.kind = CAPN_DYN_STRUCT;
		et.st = &elem;
		zs(&empty, "Empty", 1, 0, NULL, 0);
		zf(&wf[0], "decoy", CAPN_DYN_STRUCT);
		wf[0].type.st = &empty;
		zf(&wf[1], "xs", CAPN_DYN_LIST);
		wf[1].offset = 1;
		wf[1].type.elem = &et;
		zs(&wrap, "Wrap2", 0, 2, wf, 2);
		schema = &wrap;
		root = capn_new_struct(capn_root(&c).seg, 0, 2);
		capn_setp(root, 0, capn_new_struct(root.seg, 8, 0));
		{
			capn_ptr list = capn_new_struct_list(root.seg, depth, 8, 1);
			capn_setp(root, 1, list);
			for (i = 0; i < depth; i++) {
				capn_ptr el = capn_getp(list, i, 0);
				capn_write32(el, 0, 9);
				capn_setp(el, 0, el);
			}
		}
	} else if (strcmp(shape, "diamond") == 0) {
		static struct capn_dyn_field df[2];
		static struct capn_dyn_struct ds;
		capn_ptr nodes[10];
		int n = depth > 10 ? 10 : depth;

		zf(&df[0], "a", CAPN_DYN_STRUCT);
		zf(&df[1], "b", CAPN_DYN_STRUCT);
		df[1].offset = 1;
		zs(&ds, "D", 0, 2, df, 2);
		df[0].type.st = &ds;
		df[1].type.st = &ds;
		schema = &ds;
		for (i = 0; i < n; i++)
			nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 2);
		for (i = 0; i < n - 1; i++) {
			if (capn_setp(nodes[i], 0, nodes[i + 1]) != 0)
				return 3;
			if (capn_setp(nodes[i], 1, nodes[i + 1]) != 0)
				return 3;
		}
		root = nodes[0];
	} else if (strcmp(shape, "fan") == 0) {
		/* clang -O2 reuses these stack slots before the encode call. */
		static struct capn_dyn_field cf, ef, xf;
		static struct capn_dyn_struct child, elem, fan;
		static struct capn_dyn_type ft;
		capn_ptr one, list;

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
		schema = &fan;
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
	} else if (strcmp(shape, "flatnull") == 0) {
		static struct capn_dyn_field nf[2];
		static struct capn_dyn_struct node;

		zf(&nf[0], "k", CAPN_DYN_INT32);
		zf(&nf[1], "child", CAPN_DYN_STRUCT);
		nf[1].json_flatten = 1;
		zs(&node, "Node", 1, 1, nf, 2);
		nf[1].type.st = &node;
		schema = &node;
		root = capn_new_struct(capn_root(&c).seg, 8, 1);
		if (root.type == CAPN_NULL)
			return 3;
		capn_write32(root, 0, 1);
	} else if (strcmp(shape, "flathvy") == 0) {
		enum { N = 16 };
		static struct capn_dyn_struct hs[N];
		static struct capn_dyn_field hf[N][2];
		static char names[N][8];
		capn_ptr nodes[N];
		int n = depth > N ? N : depth;

		if (n < 2)
			n = 2;
		for (i = 0; i < n; i++) {
			snprintf(names[i], sizeof names[i], "k%d", i);
			zf(&hf[i][0], names[i], CAPN_DYN_INT32);
			if (i + 1 < n) {
				zf(&hf[i][1], "n", CAPN_DYN_STRUCT);
				hf[i][1].json_flatten = 1;
				zs(&hs[i], "H", 1, 1, hf[i], 2);
			} else
				zs(&hs[i], "H", 1, 0, hf[i], 1);
		}
		for (i = 0; i + 1 < n; i++)
			hf[i][1].type.st = &hs[i + 1];
		schema = &hs[0];
		for (i = 0; i < n; i++) {
			nodes[i] = capn_new_struct(capn_root(&c).seg, 8, i + 1 < n ? 1 : 0);
			if (nodes[i].type == CAPN_NULL)
				return 3;
			capn_write32(nodes[i], 0, (uint32_t) (i + 1));
		}
		for (i = 0; i + 1 < n; i++) {
			if (capn_setp(nodes[i], 0, nodes[i + 1]) != 0)
				return 3;
		}
		root = nodes[0];
	} else if (strcmp(shape, "flatdag") == 0) {
		/* One mid type and one leaf type. Every root field flattens the
		 * mid, and every mid field flattens the leaf. Prefixes keep the
		 * names distinct. depth is the width, at most 8. */
		enum { W = 8 };
		static struct capn_dyn_struct root_s, mid_s, leaf_s;
		static struct capn_dyn_field rf[W], mf[W], lf;
		static char rname[W][8], mname[W][8], rpre[W][8], mpre[W][8];
		capn_ptr leaf, mid, top;
		int w = depth > W ? W : depth;
		int n;

		if (w < 1)
			w = 1;
		zf(&lf, "k", CAPN_DYN_INT32);
		zs(&leaf_s, "Leaf", 1, 0, &lf, 1);
		for (n = 0; n < w; n++) {
			snprintf(mname[n], sizeof mname[n], "m%d", n);
			snprintf(mpre[n], sizeof mpre[n], "p%d", n);
			zf(&mf[n], mname[n], CAPN_DYN_STRUCT);
			mf[n].json_flatten = 1;
			mf[n].json_prefix = mpre[n];
			mf[n].offset = (uint32_t) n;
			mf[n].type.st = &leaf_s;
			snprintf(rname[n], sizeof rname[n], "r%d", n);
			snprintf(rpre[n], sizeof rpre[n], "q%d", n);
			zf(&rf[n], rname[n], CAPN_DYN_STRUCT);
			rf[n].json_flatten = 1;
			rf[n].json_prefix = rpre[n];
			rf[n].offset = (uint32_t) n;
			rf[n].type.st = &mid_s;
		}
		zs(&mid_s, "Mid", 0, (uint16_t) w, mf, w);
		zs(&root_s, "Root", 0, (uint16_t) w, rf, w);
		schema = &root_s;
		leaf = capn_new_struct(capn_root(&c).seg, 8, 0);
		mid = capn_new_struct(capn_root(&c).seg, 0, w);
		top = capn_new_struct(capn_root(&c).seg, 0, w);
		if (leaf.type == CAPN_NULL || mid.type == CAPN_NULL || top.type == CAPN_NULL)
			return 3;
		capn_write32(leaf, 0, 1);
		for (n = 0; n < w; n++) {
			if (capn_setp(mid, n, leaf) != 0)
				return 3;
			if (capn_setp(top, n, mid) != 0)
				return 3;
		}
		root = top;
	} else if (strcmp(shape, "types") == 0) {
		if (json_types_build(&c, depth, &schema, &root) != 0)
			return 3;
	} else if (strcmp(shape, "layer") == 0) {
		if (json_types_layer(&c, depth, &schema, &root) != 0)
			return 3;
	} else if (strcmp(shape, "wlist") == 0) {
		if (json_types_wlist(&c, depth, &schema, &root) != 0)
			return 3;
	} else if (strcmp(shape, "wroot") == 0) {
		/* One annotated struct, distinct int fields, no flatten. */
		enum { N = 2048 };
		static struct capn_dyn_struct root_s;
		static struct capn_dyn_field fields[N];
		static char names[N][8];
		static int ready;
		capn_ptr top;
		int n = depth;
		int i;

		if (n < 1)
			n = 1;
		if (n > N)
			n = N;
		if (!ready) {
			for (i = 0; i < N; i++) {
				snprintf(names[i], sizeof names[i], "f%d", i);
				zf(&fields[i], names[i], CAPN_DYN_INT32);
				fields[i].offset = (uint32_t) (i * 4);
			}
			ready = 1;
		}
		zs(&root_s, "Root", (uint16_t) ((n * 4) / 8), 0, fields, n);
		schema = &root_s;
		top = capn_new_struct(capn_root(&c).seg, n * 4, 0);
		if (top.type == CAPN_NULL)
			return 3;
		root = top;
	} else if (strcmp(shape, "star") == 0) {
		if (json_types_star(&c, depth, &schema, &root) != 0)
			return 3;
	} else if (strcmp(shape, "fdag") == 0) {
		if (json_types_fdag(&c, depth, &schema, &root) != 0)
			return 3;
	} else if (strcmp(shape, "pdag") == 0) {
		if (json_types_pdag(&c, depth, &schema, &root) != 0)
			return 3;
	} else if (strcmp(shape, "wide65") == 0) {
		/* 65 names. The list length is 256. wlist stays clamped at 64. */
		enum { N = 65, LEN = 256 };
		static struct capn_dyn_struct wide, wrap;
		static struct capn_dyn_field wf[N], xf;
		static struct capn_dyn_type et;
		static char names[N][8];
		static int ready;
		capn_ptr list, top;
		int k;

		if (!ready) {
			memset(&et, 0, sizeof et);
			for (k = 0; k < N; k++) {
				snprintf(names[k], sizeof names[k], "f%d", k);
				zf(&wf[k], names[k], CAPN_DYN_INT32);
				wf[k].offset = (uint32_t) k;
			}
			ready = 1;
		}
		zs(&wide, "Wide", (uint16_t) ((N + 1) / 2), 0, wf, N);
		et.kind = CAPN_DYN_STRUCT;
		et.st = &wide;
		zf(&xf, "xs", CAPN_DYN_LIST);
		xf.type.elem = &et;
		zs(&wrap, "Wrap", 0, 1, &xf, 1);
		schema = &wrap;
		top = capn_new_struct(capn_root(&c).seg, 0, 1);
		list = capn_new_struct_list(capn_root(&c).seg, LEN,
		                            (int) wide.data_words * 8, 0);
		if (top.type == CAPN_NULL || list.type == CAPN_NULL)
			return 3;
		if (capn_setp(top, 0, list) != 0)
			return 3;
		root = top;
	} else if (strcmp(shape, "twodag") == 0) {
		/* Two types per layer. Each has flatten edges to both types
		 * of the next layer. The message sets pointer 0 only.
		 * depth is the layer count, at most 24. */
		enum { MAXL = 24 };
		static struct capn_dyn_struct ts[MAXL][2];
		static struct capn_dyn_field tf[MAXL][2][2];
		static const char pre_a[] = "a";
		static const char pre_b[] = "b";
		capn_ptr node[MAXL][2];
		int n = depth > MAXL ? MAXL : depth;
		int layer, side;

		if (n < 2)
			n = 2;
		for (layer = 0; layer < n; layer++) {
			for (side = 0; side < 2; side++) {
				if (layer + 1 == n) {
					if (side == 0) {
						zf(&tf[layer][side][0], "t", CAPN_DYN_INT32);
						zs(&ts[layer][side], "A", 1, 0, tf[layer][side], 1);
					} else
						zs(&ts[layer][side], "B", 0, 0, NULL, 0);
				} else {
					zf(&tf[layer][side][0], "a", CAPN_DYN_STRUCT);
					zf(&tf[layer][side][1], "b", CAPN_DYN_STRUCT);
					tf[layer][side][0].json_flatten = 1;
					tf[layer][side][1].json_flatten = 1;
					tf[layer][side][0].json_prefix = pre_a;
					tf[layer][side][1].json_prefix = pre_b;
					tf[layer][side][1].offset = 1;
					zs(&ts[layer][side], side ? "B" : "A", 0, 2,
					   tf[layer][side], 2);
				}
			}
		}
		for (layer = 0; layer + 1 < n; layer++) {
			for (side = 0; side < 2; side++) {
				tf[layer][side][0].type.st = &ts[layer + 1][0];
				tf[layer][side][1].type.st = &ts[layer + 1][1];
			}
		}
		schema = &ts[0][0];
		for (layer = 0; layer < n; layer++) {
			for (side = 0; side < 2; side++) {
				int words = (layer + 1 == n && side == 0) ? 8 : 0;
				int ptrs = (layer + 1 == n) ? 0 : 2;

				node[layer][side] = capn_new_struct(capn_root(&c).seg, words, ptrs);
				if (node[layer][side].type == CAPN_NULL)
					return 3;
			}
		}
		capn_write32(node[n - 1][0], 0, 1);
		for (layer = 0; layer + 1 < n; layer++) {
			if (capn_setp(node[layer][0], 0, node[layer + 1][0]) != 0)
				return 3;
		}
		root = node[0][0];
	} else if (strcmp(shape, "jnest") == 0) {
		/* depth nested joined objects over one 128KB text leaf. */
		enum { MAXN = 64, TEXTN = 131072 };
		static struct capn_dyn_struct hs[MAXN];
		static struct capn_dyn_field hf[MAXN];
		static char body[TEXTN + 1];
		static int ready;
		capn_ptr *nodes;
		capn_text tx;
		int n = depth > MAXN ? MAXN : depth;
		int k;

		if (n < 2)
			n = 2;
		if (!ready) {
			memset(body, 'a', TEXTN);
			body[TEXTN] = 0;
			ready = 1;
		}
		for (k = 0; k < n; k++) {
			if (k + 1 == n) {
				zf(&hf[k], "t", CAPN_DYN_TEXT);
				zs(&hs[k], "Leaf", 0, 1, &hf[k], 1);
			} else {
				zf(&hf[k], "c", CAPN_DYN_STRUCT);
				hf[k].json_flatten = 1;
				hf[k].json_prefix = "n";
				zs(&hs[k], "Nest", 0, 1, &hf[k], 1);
			}
		}
		for (k = 0; k + 1 < n; k++)
			hf[k].type.st = &hs[k + 1];
		schema = &hs[0];
		nodes = calloc((size_t) n, sizeof *nodes);
		if (nodes == NULL)
			return 3;
		for (k = 0; k < n; k++) {
			nodes[k] = capn_new_struct(capn_root(&c).seg, 0, 1);
			if (nodes[k].type == CAPN_NULL) {
				free(nodes);
				return 3;
			}
		}
		memset(&tx, 0, sizeof tx);
		tx.len = TEXTN;
		tx.str = body;
		if (capn_set_text(nodes[n - 1], 0, tx) != 0) {
			free(nodes);
			return 3;
		}
		for (k = 0; k + 1 < n; k++) {
			if (capn_setp(nodes[k], 0, nodes[k + 1]) != 0) {
				free(nodes);
				return 3;
			}
		}
		root = nodes[0];
		free(nodes);
	} else if (strcmp(shape, "kclose") == 0) {
		/* Joined root, two data keys, one list key. Each list element
		 * is a different joined child and closes before the next opens.
		 * depth is the child count, at least 8. */
		enum { MAXK = 12 };
		static struct capn_dyn_struct root_s, elem_s, leaf_s, kids[MAXK];
		static struct capn_dyn_field rf[4], ef[MAXK], kf[MAXK][2];
		static struct capn_dyn_type et;
		static char knames[MAXK][8], anames[MAXK][8];
		capn_ptr top, list;
		int n = depth < 8 ? 8 : depth;
		int i;

		if (n > MAXK)
			n = MAXK;
		zs(&leaf_s, "Leaf", 0, 0, NULL, 0);
		for (i = 0; i < n; i++) {
			snprintf(knames[i], sizeof knames[i], "k%d", i);
			zf(&kf[i][0], knames[i], CAPN_DYN_INT32);
			zf(&kf[i][1], "f", CAPN_DYN_STRUCT);
			kf[i][1].json_flatten = 1;
			kf[i][1].is_group = 1;
			kf[i][1].type.st = &leaf_s;
			zs(&kids[i], "Kid", 1, 0, kf[i], 2);
			snprintf(anames[i], sizeof anames[i], "a%d", i);
			zf(&ef[i], anames[i], CAPN_DYN_STRUCT);
			ef[i].discriminant = (uint16_t) i;
			ef[i].type.st = &kids[i];
		}
		zs(&elem_s, "Elem", 1, 1, ef, n);
		elem_s.union_count = (uint16_t) n;
		elem_s.union_offset = 0;
		memset(&et, 0, sizeof et);
		et.kind = CAPN_DYN_STRUCT;
		et.st = &elem_s;
		zf(&rf[0], "p0", CAPN_DYN_INT32);
		zf(&rf[1], "p1", CAPN_DYN_INT32);
		rf[1].offset = 1;
		zf(&rf[2], "j", CAPN_DYN_STRUCT);
		rf[2].json_flatten = 1;
		rf[2].is_group = 1;
		rf[2].type.st = &leaf_s;
		zf(&rf[3], "xs", CAPN_DYN_LIST);
		rf[3].type.elem = &et;
		zs(&root_s, "Root", 1, 1, rf, 4);
		schema = &root_s;
		top = capn_new_struct(capn_root(&c).seg, 8, 1);
		list = capn_new_struct_list(capn_root(&c).seg, n, 8, 1);
		if (top.type == CAPN_NULL || list.type == CAPN_NULL)
			return 3;
		capn_write32(top, 0, 1);
		capn_write32(top, 4, 2);
		if (capn_setp(top, 0, list) != 0)
			return 3;
		for (i = 0; i < n; i++) {
			capn_ptr el = capn_getp(list, i, 0);
			capn_ptr ch = capn_new_struct(capn_root(&c).seg, 8, 0);

			if (el.type == CAPN_NULL || ch.type == CAPN_NULL)
				return 3;
			capn_write16(el, 0, (uint16_t) i);
			capn_write32(ch, 0, (uint32_t) (i + 1));
			if (capn_setp(el, 0, ch) != 0)
				return 3;
		}
		root = top;
	} else if (strcmp(shape, "kwide") == 0) {
		/* Wide joined parent and a chain of nested joined closes.
		 * depth is the chain length, at least 8. */
		enum { W = 32, MAXN = 64 };
		static struct capn_dyn_struct ps, hs[MAXN], leaf_s;
		static struct capn_dyn_field pf[W + 2], hf[MAXN][3];
		static char names[W][8];
		capn_ptr *nodes;
		int n = depth < 8 ? 8 : depth;
		int k;

		if (n > MAXN)
			n = MAXN;
		zs(&leaf_s, "Leaf", 0, 0, NULL, 0);
		for (k = 0; k < W; k++) {
			snprintf(names[k], sizeof names[k], "f%d", k);
			zf(&pf[k], names[k], CAPN_DYN_INT32);
			pf[k].offset = (uint32_t) k;
		}
		zf(&pf[W], "n", CAPN_DYN_STRUCT);
		pf[W].offset = 0;
		zf(&pf[W + 1], "j", CAPN_DYN_STRUCT);
		pf[W + 1].json_flatten = 1;
		pf[W + 1].is_group = 1;
		pf[W + 1].type.st = &leaf_s;
		zs(&ps, "Root", (uint16_t) (W / 2), 1, pf, W + 2);
		for (k = 0; k < n; k++) {
			int last = k + 1 == n;

			zf(&hf[k][0], "k", CAPN_DYN_INT32);
			if (last) {
				zf(&hf[k][1], "j", CAPN_DYN_STRUCT);
				hf[k][1].json_flatten = 1;
				hf[k][1].is_group = 1;
				hf[k][1].type.st = &leaf_s;
				zs(&hs[k], "Nest", 1, 0, hf[k], 2);
			} else {
				zf(&hf[k][1], "n", CAPN_DYN_STRUCT);
				hf[k][1].type.st = &hs[k + 1];
				zf(&hf[k][2], "j", CAPN_DYN_STRUCT);
				hf[k][2].json_flatten = 1;
				hf[k][2].is_group = 1;
				hf[k][2].type.st = &leaf_s;
				zs(&hs[k], "Nest", 1, 1, hf[k], 3);
			}
		}
		pf[W].type.st = &hs[0];
		schema = &ps;
		nodes = calloc((size_t) n + 1, sizeof *nodes);
		if (nodes == NULL)
			return 3;
		nodes[0] = capn_new_struct(capn_root(&c).seg, W * 4, 1);
		if (nodes[0].type == CAPN_NULL) {
			free(nodes);
			return 3;
		}
		capn_write32(nodes[0], 0, 1);
		for (k = 0; k < n; k++) {
			int ptrs = k + 1 == n ? 0 : 1;

			nodes[k + 1] = capn_new_struct(capn_root(&c).seg, 8, ptrs);
			if (nodes[k + 1].type == CAPN_NULL) {
				free(nodes);
				return 3;
			}
			capn_write32(nodes[k + 1], 0, (uint32_t) (k + 1));
		}
		if (capn_setp(nodes[0], 0, nodes[1]) != 0) {
			free(nodes);
			return 3;
		}
		for (k = 0; k + 1 < n; k++) {
			if (capn_setp(nodes[k + 1], 0, nodes[k + 2]) != 0) {
				free(nodes);
				return 3;
			}
		}
		root = nodes[0];
		free(nodes);
	} else if (strcmp(shape, "kforest") == 0) {
		/* Fixed 1000 chains. Each chain is 64 structs with 32 ints.
		 * No flatten field, so the chains stay out of the key table.
		 * Ancestors of a node are that chain and the root.
		 * depth below 1000 is raised to 1000, and depth above 1000
		 * is cut to 1000. */
		enum { CHAINS = 1000, CHAIN = 64, W = 32 };
		static struct capn_dyn_struct node_s, root_s;
		static struct capn_dyn_field nf[W + 1], rf[CHAINS];
		static char wnames[W][8], fnames[CHAINS][8];
		capn_ptr *nodes;
		capn_ptr top;
		int n = depth < CHAINS ? CHAINS : depth;
		int i, k;

		if (n > CHAINS)
			n = CHAINS;
		for (k = 0; k < W; k++) {
			snprintf(wnames[k], sizeof wnames[k], "w%d", k);
			zf(&nf[k], wnames[k], CAPN_DYN_INT32);
			nf[k].offset = (uint32_t) k;
		}
		zf(&nf[W], "n", CAPN_DYN_STRUCT);
		nf[W].type.st = &node_s;
		zs(&node_s, "Node", (uint16_t) (W / 2), 1, nf, W + 1);
		for (i = 0; i < n; i++) {
			snprintf(fnames[i], sizeof fnames[i], "f%04d", i);
			zf(&rf[i], fnames[i], CAPN_DYN_STRUCT);
			rf[i].offset = (uint32_t) i;
			rf[i].type.st = &node_s;
		}
		zs(&root_s, "Root", 0, (uint16_t) n, rf, n);
		schema = &root_s;
		top = capn_new_struct(capn_root(&c).seg, 0, n);
		if (top.type == CAPN_NULL)
			return 3;
		nodes = calloc((size_t) n * CHAIN, sizeof *nodes);
		if (nodes == NULL)
			return 3;
		for (i = 0; i < n; i++) {
			for (k = 0; k < CHAIN; k++) {
				nodes[i * CHAIN + k] =
				    capn_new_struct(capn_root(&c).seg, W * 4, 1);
				if (nodes[i * CHAIN + k].type == CAPN_NULL) {
					free(nodes);
					return 3;
				}
				capn_write32(nodes[i * CHAIN + k], 0,
				             (uint32_t) (k + 1));
			}
			for (k = 0; k + 1 < CHAIN; k++) {
				if (capn_setp(nodes[i * CHAIN + k], 0,
				              nodes[i * CHAIN + k + 1]) != 0) {
					free(nodes);
					return 3;
				}
			}
			if (capn_setp(top, i, nodes[i * CHAIN]) != 0) {
				free(nodes);
				return 3;
			}
		}
		root = top;
		free(nodes);
	} else if (strcmp(shape, "cdag") == 0) {
		/* Two types per layer. Every layer flattens into the next,
		 * and the last layer flattens back into the first. depth is
		 * the layer count and is at least 24. */
		enum { MAXL = 24 };
		static struct capn_dyn_struct ts[MAXL][2];
		static struct capn_dyn_field tf[MAXL][2][3];
		static const char pre_a[] = "a";
		static const char pre_b[] = "b";
		capn_ptr node[MAXL][2];
		int n = depth < MAXL ? MAXL : depth;
		int layer, side;

		if (n > MAXL)
			n = MAXL;
		for (layer = 0; layer < n; layer++) {
			int next = layer + 1 == n ? 0 : layer + 1;

			for (side = 0; side < 2; side++) {
				zf(&tf[layer][side][0], "a", CAPN_DYN_STRUCT);
				zf(&tf[layer][side][1], "b", CAPN_DYN_STRUCT);
				tf[layer][side][0].json_flatten = 1;
				tf[layer][side][1].json_flatten = 1;
				tf[layer][side][0].json_prefix = pre_a;
				tf[layer][side][1].json_prefix = pre_b;
				tf[layer][side][1].offset = 1;
				if (side == 0) {
					zf(&tf[layer][side][2], "t", CAPN_DYN_INT32);
					zs(&ts[layer][side], "A", 1, 2, tf[layer][side], 3);
				} else
					zs(&ts[layer][side], "B", 0, 2, tf[layer][side], 2);
				tf[layer][side][0].type.st = &ts[next][0];
				tf[layer][side][1].type.st = &ts[next][1];
			}
		}
		schema = &ts[0][0];
		for (layer = 0; layer < n; layer++) {
			for (side = 0; side < 2; side++) {
				int words = side == 0 ? 8 : 0;

				node[layer][side] = capn_new_struct(capn_root(&c).seg, words, 2);
				if (node[layer][side].type == CAPN_NULL)
					return 3;
			}
		}
		capn_write32(node[n - 1][0], 0, 1);
		for (layer = 0; layer + 1 < n; layer++) {
			if (capn_setp(node[layer][0], 0, node[layer + 1][0]) != 0)
				return 3;
		}
		root = node[0][0];
	} else if (strcmp(shape, "ldag") == 0) {
		/* cdag with the last layer's flatten edges removed.
		 * Depth stays 24. Each earlier layer keeps the fan of
		 * two flatten fields. Side A of every layer keeps int t. */
		enum { MAXL = 24 };
		static struct capn_dyn_struct ts[MAXL][2];
		static struct capn_dyn_field tf[MAXL][2][3];
		static const char pre_a[] = "a";
		static const char pre_b[] = "b";
		capn_ptr node[MAXL][2];
		int n = depth < MAXL ? MAXL : depth;
		int layer, side;

		if (n > MAXL)
			n = MAXL;
		for (layer = 0; layer < n; layer++) {
			int last = layer + 1 == n;

			for (side = 0; side < 2; side++) {
				if (last) {
					if (side == 0) {
						zf(&tf[layer][side][0], "t", CAPN_DYN_INT32);
						zs(&ts[layer][side], "A", 1, 0,
						   tf[layer][side], 1);
					} else
						zs(&ts[layer][side], "B", 0, 0, NULL, 0);
				} else {
					int next = layer + 1;

					zf(&tf[layer][side][0], "a", CAPN_DYN_STRUCT);
					zf(&tf[layer][side][1], "b", CAPN_DYN_STRUCT);
					tf[layer][side][0].json_flatten = 1;
					tf[layer][side][1].json_flatten = 1;
					tf[layer][side][0].json_prefix = pre_a;
					tf[layer][side][1].json_prefix = pre_b;
					tf[layer][side][1].offset = 1;
					if (side == 0) {
						zf(&tf[layer][side][2], "t", CAPN_DYN_INT32);
						zs(&ts[layer][side], "A", 1, 2,
						   tf[layer][side], 3);
					} else
						zs(&ts[layer][side], "B", 0, 2,
						   tf[layer][side], 2);
					tf[layer][side][0].type.st = &ts[next][0];
					tf[layer][side][1].type.st = &ts[next][1];
				}
			}
		}
		schema = &ts[0][0];
		for (layer = 0; layer < n; layer++) {
			for (side = 0; side < 2; side++) {
				int last = layer + 1 == n;
				int words = side == 0 ? 8 : 0;
				int ptrs = last ? 0 : 2;

				node[layer][side] = capn_new_struct(
				    capn_root(&c).seg, words, ptrs);
				if (node[layer][side].type == CAPN_NULL)
					return 3;
			}
		}
		capn_write32(node[n - 1][0], 0, 1);
		for (layer = 0; layer + 1 < n; layer++) {
			if (capn_setp(node[layer][0], 0, node[layer + 1][0]) != 0)
				return 3;
		}
		root = node[0][0];
	} else if (strcmp(shape, "hop") == 0) {
		/* Root flattens to A, A flattens to B, and B flattens back
		 * to A. The cycle is three structs, not a self-pointer.
		 * Static storage outlives the encode call. */
		static struct capn_dyn_field fr, fa, fb;
		static struct capn_dyn_struct hop_r, hop_a, hop_b;
		capn_ptr r, a, b;

		zf(&fr, "a", CAPN_DYN_STRUCT);
		zf(&fa, "b", CAPN_DYN_STRUCT);
		zf(&fb, "a", CAPN_DYN_STRUCT);
		zs(&hop_r, "R", 0, 1, &fr, 1);
		zs(&hop_a, "A", 0, 1, &fa, 1);
		zs(&hop_b, "B", 0, 1, &fb, 1);
		fr.json_flatten = 1;
		fr.type.st = &hop_a;
		fa.json_flatten = 1;
		fa.type.st = &hop_b;
		fb.json_flatten = 1;
		fb.type.st = &hop_a;
		schema = &hop_r;
		r = capn_new_struct(capn_root(&c).seg, 0, 1);
		a = capn_new_struct(r.seg, 0, 1);
		b = capn_new_struct(r.seg, 0, 1);
		if (r.type == CAPN_NULL || a.type == CAPN_NULL || b.type == CAPN_NULL)
			return 3;
		if (capn_setp(r, 0, a) != 0 || capn_setp(a, 0, b) != 0 ||
		    capn_setp(b, 0, a) != 0)
			return 3;
		root = r;
	} else
		return 2;
	if (root.type == CAPN_NULL)
		return 2;
	if (argc > 4) {
		int nest = atoi(argv[4]);

		if (nest > 0)
			c.nesting_limit = nest;
	}
	enter = dlsym(RTLD_DEFAULT, "s49_enter");
	leave = dlsym(RTLD_DEFAULT, "s49_leave");
	{
		void (*walk)(const struct capn_dyn_struct *, capn_ptr, int);

		/* The peak driver links this. A timing driver leaves it unset.
		 * The walk runs before the counter arms, so its mallocs stay
		 * outside the measured window. */
		walk = dlsym(RTLD_DEFAULT, "s49_walk");
		if (walk != NULL)
			walk(schema, root, pretty);
	}
	struct timespec t0, t1;
	printf("CYCLE %d\n", schema_flatten_back(schema));
	clock_gettime(CLOCK_MONOTONIC, &t0);
	if (enter)
		enter();
	c.decode_err = 0;
	out = capn_dyn_to_json(schema, root, flags);
	if (leave)
		leave();
	clock_gettime(CLOCK_MONOTONIC, &t1);
	printf("USEC %lld\n", (long long)((t1.tv_sec - t0.tv_sec) * 1000000LL + (t1.tv_nsec - t0.tv_nsec) / 1000LL));
	if (out == NULL) {
		printf("DOC 0 0 %d\n", c.decode_err);
		status();
		return 2;
	}
	printf("DOC %zu %u %d\n", strlen(out), fnv(out), c.decode_err);
	printf("TRAV %zu\n", c.traversal_used);
	status();
	free(out);
	capn_free(&c);
	return 0;
}
