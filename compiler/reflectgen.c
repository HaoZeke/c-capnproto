/* reflectgen.c - schema descriptor tables for $C.reflect
 *
 * For every struct, group and enum in a file, emit a const descriptor the
 * runtime in lib/capn-dyn.c walks to read, print and build messages
 * without generated per-type code. Descriptors hold names, types, slot
 * offsets, union discriminants, scalar defaults and the bytes of struct,
 * list, text and data defaults. An unset pointer still counts as absent
 * when printing, which is what capnp decode does.
 */

#define _DEFAULT_SOURCE

#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "codecgen.h"
#include "reflectgen.h"

static int g_tcount;
static int g_dcount;

static struct node *file_of(struct node *n) {
	while (n && n->n.which != Node_file && n->n.scopeId) {
		n = find_node(n->n.scopeId);
	}
	return n;
}

int reflect_file_enabled(struct node *file) {
	int i;
	if (file == NULL)
		return 0;
	for (i = 0; i < capn_len(file->n.annotations); i++) {
		struct Annotation a;
		get_Annotation(&a, file->n.annotations, i);
		if (a.id == ANNOTATION_REFLECT)
			return 1;
	}
	return 0;
}

#define JSON_NAME_ID 0xfa5b1fd61c2e7c3dull
#define JSON_FLATTEN_ID 0x82d3e852af0336bfull
#define JSON_DISC_ID 0xcfa794e8d19a0162ull
#define JSON_BASE64_ID 0xd7d879450a253e4bull
#define JSON_HEX_ID 0xf061e22f0ae5c7b5ull

static int find_anno(Annotation_list list, uint64_t id, struct Annotation *a)
{
	int i, n = capn_len(list);
	for (i = 0; i < n; i++) {
		get_Annotation(a, list, i);
		if (a->id == id)
			return 1;
	}
	return 0;
}

static int anno_text(struct Annotation *a, capn_text *out)
{
	struct Value v;
	memset(&v, 0, sizeof v);
	if (!Value_has_text(a->value))
		return 0;
	read_Value(&v, a->value);
	if (v.text.str == NULL)
		return 0;
	*out = v.text;
	return 1;
}

static int anno_field_text(struct Annotation *a, int idx, capn_text *out, int *set)
{
	struct Value v;
	capn_ptr p;
	capn_text def = {0, "", NULL};
	memset(&v, 0, sizeof v);
	read_Value(&v, a->value);
	*set = 0;
	if (v.which != Value__struct)
		return 0;
	/* capn_getp follows a far pointer but keeps the old segment, so a
	 * value whose struct sits in the next segment is resolved here first. */
	capn_resolve_struct(&v._struct);
	p = capn_getp(v._struct, idx, 1);
	if (p.type == CAPN_NULL)
		return 1;
	*out = capn_get_text(v._struct, idx, def);
	*set = out->str != NULL && out->str != def.str;
	return 1;
}

static struct field *group_field_in(struct node *scope, uint64_t gid)
{
	int i, nf;
	if (scope == NULL || scope->n.which != Node__struct)
		return NULL;
	nf = capn_len(scope->n._struct.fields);
	for (i = 0; i < nf; i++) {
		struct field *f = &scope->fields[i];
		struct field *inner;
		if (f->f.which == Field_group && f->f.group.typeId == gid)
			return f;
		inner = group_field_in(f->group, gid);
		if (inner)
			return inner;
	}
	return NULL;
}

static struct field *find_group_field(struct node *g)
{
	struct node *file = file_of(g);
	struct node *n;
	if (file == NULL)
		return NULL;
	for (n = file->file_nodes; n != NULL; n = n->next_file_node) {
		struct field *f = group_field_in(n, g->n.id);
		if (f)
			return f;
	}
	return NULL;
}

static void add_cstr(struct str *s, const char *p, int len) {
	int i;
	str_addf(s, "\"");
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) p[i];
		if (c == '"' || c == '\\') {
			str_addf(s, "\\%c", c);
		} else if (c >= 0x20 && c < 0x7f && c != '?') {
			str_addf(s, "%c", c);
		} else {
			/* three octal digits cannot swallow a following digit */
			str_addf(s, "\\%03o", c);
		}
	}
	str_addf(s, "\"");
}

static const char *kind_name(enum Type_which w) {
	switch (w) {
	case Type__void: return "CAPN_DYN_VOID";
	case Type__bool: return "CAPN_DYN_BOOL";
	case Type_int8: return "CAPN_DYN_INT8";
	case Type_int16: return "CAPN_DYN_INT16";
	case Type_int32: return "CAPN_DYN_INT32";
	case Type_int64: return "CAPN_DYN_INT64";
	case Type_uint8: return "CAPN_DYN_UINT8";
	case Type_uint16: return "CAPN_DYN_UINT16";
	case Type_uint32: return "CAPN_DYN_UINT32";
	case Type_uint64: return "CAPN_DYN_UINT64";
	case Type_float32: return "CAPN_DYN_FLOAT32";
	case Type_float64: return "CAPN_DYN_FLOAT64";
	case Type_text: return "CAPN_DYN_TEXT";
	case Type_data: return "CAPN_DYN_DATA";
	case Type__list: return "CAPN_DYN_LIST";
	case Type__enum: return "CAPN_DYN_ENUM";
	case Type__struct: return "CAPN_DYN_STRUCT";
	case Type__interface: return "CAPN_DYN_INTERFACE";
	default: return "CAPN_DYN_ANYPOINTER";
	}
}

/* The C expression naming a struct descriptor, or NULL when that type's
 * file does not carry $C.reflect and so has no descriptor to link to. */
static const char *struct_ref(struct str *buf, uint64_t id) {
	struct node *n = find_node(id);
	struct node *file = file_of(n);
	if (!reflect_file_enabled(file))
		return "NULL";
	if (n->n._struct.isGroup)
		return strf(buf, "&capn_dyn_g%" PRIx64, id);
	return strf(buf, "&%s_dyn", n->name.str);
}

static const char *enum_ref(struct str *buf, uint64_t id) {
	struct node *n = find_node(id);
	if (!reflect_file_enabled(file_of(n)))
		return "NULL";
	return strf(buf, "&%s_dyn", n->name.str);
}

static void emit_type(struct str *pre, struct str *lit, Type_ptr tp);

/* Emit the binding tables for a brand and return the name of the brand
 * object, or "NULL" when the type is not parameterised. */
static const char *emit_brand(struct str *pre, struct str *name, Brand_ptr bp) {
	struct Brand br;
	int i, ns;

	if (bp.p.type == CAPN_NULL)
		return "NULL";
	read_Brand(&br, bp);
	ns = capn_len(br.scopes);
	if (ns == 0)
		return "NULL";

	{
		struct str scopes = STR_INIT;
		for (i = 0; i < ns; i++) {
			struct Brand_Scope sc;
			struct str params = STR_INIT;
			int nb = 0, j;
			int n = ++g_tcount;

			get_Brand_Scope(&sc, br.scopes, i);
			if (sc.which == Brand_Scope_bind) {
				nb = capn_len(sc.bind);
				for (j = 0; j < nb; j++) {
					struct Brand_Binding bd;
					struct str lit = STR_INIT;
					get_Brand_Binding(&bd, sc.bind, j);
					if (bd.which == Brand_Binding_type)
						emit_type(pre, &lit, bd.type);
					else
						str_addf(&lit, "{CAPN_DYN_ANYPOINTER, NULL, NULL, NULL, NULL, 0ull, 0u}");
					str_addf(&params, "\t%s,\n", lit.str);
					str_release(&lit);
				}
				if (nb)
					str_addf(pre, "static const struct capn_dyn_type capn_dyn_bp%d[] = {\n%s};\n", n, params.str);
			}
			str_addf(&scopes, "\t{0x%" PRIx64 "ull, %d, %d, %s},\n", sc.scopeId,
					sc.which == Brand_Scope_inherit, nb, nb ? strf(&params, "capn_dyn_bp%d", n) : "NULL");
			str_release(&params);
		}
		{
			int n = ++g_tcount;
			str_addf(pre, "static const struct capn_dyn_scope capn_dyn_bs%d[] = {\n%s};\n", n, scopes.str);
			str_addf(pre, "static const struct capn_dyn_brand capn_dyn_b%d = {%d, capn_dyn_bs%d};\n", n, ns, n);
			strf(name, "&capn_dyn_b%d", n);
		}
		str_release(&scopes);
	}
	return name->str;
}

/* Emit a type literal into `lit`, and any tables it points at into `pre`. */
static void emit_type(struct str *pre, struct str *lit, Type_ptr tp) {
	struct Type t;
	struct str a = STR_INIT, b = STR_INIT, br = STR_INIT;
	const char *st = "NULL", *en = "NULL", *elem = "NULL", *brand = "NULL";
	const char *kind;
	uint64_t scope = 0;
	unsigned index = 0;

	read_Type(&t, tp);
	kind = kind_name(t.which);
	switch (t.which) {
	case Type__struct:
		st = struct_ref(&a, t._struct.typeId);
		brand = emit_brand(pre, &br, t._struct.brand);
		break;
	case Type__enum:
		en = enum_ref(&b, t._enum.typeId);
		break;
	case Type__list: {
		struct str inner = STR_INIT;
		struct str name = STR_INIT;
		emit_type(pre, &inner, t._list.elementType);
		strf(&name, "capn_dyn_t%d", ++g_tcount);
		str_addf(pre, "static const struct capn_dyn_type %s = %s;\n", name.str, inner.str);
		elem = strf(&b, "&%s", name.str);
		str_release(&inner);
		str_release(&name);
		break;
	}
	case Type_anyPointer:
		if (t.anyPointer.which == Type_anyPointer_parameter) {
			kind = "CAPN_DYN_PARAM";
			scope = t.anyPointer.parameter.scopeId;
			index = t.anyPointer.parameter.parameterIndex;
		}
		break;
	default:
		break;
	}
	str_addf(lit, "{%s, %s, %s, %s, %s, 0x%" PRIx64 "ull, %uu}", kind, st, en, elem, brand, scope, index);
	str_release(&a);
	str_release(&b);
	str_release(&br);
}

static uint64_t default_bits(struct Type *t, struct Value *v) {
	switch (t->which) {
	case Type__bool: return v->_bool ? 1 : 0;
	case Type_int8: return (uint8_t) v->int8;
	case Type_uint8: return v->uint8;
	case Type_int16: return (uint16_t) v->int16;
	case Type_uint16: return v->uint16;
	case Type__enum: return v->_enum;
	case Type_int32: return (uint32_t) v->int32;
	case Type_uint32: return v->uint32;
	case Type_float32: return capn_from_f32(v->float32);
	case Type_int64: return (uint64_t) v->int64;
	case Type_uint64: return v->uint64;
	case Type_float64: return capn_from_f64(v->float64);
	default: return 0;
	}
}

/* Copy a pointer default into its own message and emit a capn_ptr that
 * addresses those bytes. expr receives "&capn_dyn_dpN" or "NULL". */
static void emit_default_ptr(struct str *pre, struct str *expr, int is_text,
                             capn_text text, capn_ptr src)
{
	struct capn dst;
	capn_ptr root, out;
	int n, off;

	str_reset(expr);
	str_addf(expr, "NULL");
	memset(&dst, 0, sizeof dst);
	capn_init_malloc(&dst);
	root = capn_root(&dst);
	if (is_text) {
		if (capn_set_text(root, 0, text))
			goto done;
	} else if (capn_setp(root, 0, src)) {
		goto done;
	}
	out = capn_getp(root, 0, 1);
	if (out.type == CAPN_NULL)
		goto done;

	n = ++g_dcount;
	if ((out.type == CAPN_LIST || out.type == CAPN_PTR_LIST || out.type == CAPN_BIT_LIST) &&
	    out.len == 0 && out.data == NULL) {
		str_reset(expr);
		str_addf(pre, "static const capn_ptr capn_dyn_dp%d = {%u,0,0,%u,%u,%u,0,NULL,NULL,0,0};\n",
		         n, out.type, out.is_composite_list, out.datasz, out.ptrs);
		str_addf(expr, "&capn_dyn_dp%d", n);
		goto done;
	}
	if (out.seg == NULL || out.data == NULL || out.seg->data == NULL)
		goto done;
	off = (int) (out.data - out.seg->data);
	if (off < 0 || (size_t) off > out.seg->len)
		goto done;

	{
		struct capn_segment *segs[64];
		struct capn_segment *s;
		int nseg = 0, si, owner = -1;
		uint32_t segnum = 0;

		/* Far pointers in a default resolve through `seg->capn`. One
		 * byte array per segment, 8-aligned, chained on a static capn
		 * whose lookup walks that chain. */
		for (s = dst.seglist; s != NULL && nseg < 64; s = s->next)
			segs[nseg++] = s;
		if (nseg == 64 && s != NULL)
			goto done;
		for (si = 0; si < nseg; si++) {
			if (segs[si] == out.seg)
				owner = si;
			if (segs[si]->id >= segnum)
				segnum = segs[si]->id + 1;
		}
		if (owner < 0)
			goto done;

		str_reset(expr);
		str_addf(pre, "static struct capn capn_dyn_dc%d;\n", n);
		for (si = 0; si < nseg; si++)
			str_addf(pre, "static struct capn_segment capn_dyn_ds%d_%d;\n", n, si);
		str_addf(pre,
		         "static struct capn_segment *capn_dyn_lu%d(void *user, uint32_t id) {\n"
		         "\tstruct capn_segment *s = (struct capn_segment *) user;\n"
		         "\twhile (s) { if (s->id == id) return s; s = s->next; }\n"
		         "\treturn NULL;\n}\n",
		         n);
		for (si = 0; si < nseg; si++) {
			size_t slen = segs[si]->len;
			size_t bi;
			str_addf(pre,
			         "static const union { uint64_t align; uint8_t bytes[%zu]; } capn_dyn_db%d_%d = { .bytes = {",
			         slen, n, si);
			for (bi = 0; bi < slen; bi++) {
				if (bi)
					str_addf(pre, ",");
				str_addf(pre, "%u", (unsigned char) segs[si]->data[bi]);
			}
			str_addf(pre, "} };\n");
		}
		for (si = 0; si < nseg; si++) {
			str_addf(pre, "static struct capn_segment capn_dyn_ds%d_%d = {{0},", n, si);
			if (si + 1 < nseg)
				str_addf(pre, "&capn_dyn_ds%d_%d,", n, si + 1);
			else
				str_addf(pre, "0,");
			str_addf(pre, "&capn_dyn_dc%d,%u,(char*)capn_dyn_db%d_%d.bytes,%zu,%zu,0};\n",
			         n, segs[si]->id, n, si, segs[si]->len, segs[si]->len);
		}
		str_addf(pre,
		         "static struct capn capn_dyn_dc%d = {capn_dyn_lu%d,0,0,&capn_dyn_ds%d_0,0,0,%u,0,0,&capn_dyn_ds%d_0,",
		         n, n, n, segnum, n);
		if (nseg > 1)
			str_addf(pre, "&capn_dyn_ds%d_%d,", n, nseg - 1);
		else
			str_addf(pre, "&capn_dyn_ds%d_0,", n);
		str_addf(pre, "0,0,0};\n");
		str_addf(pre,
		         "static const capn_ptr capn_dyn_dp%d = {%u,%u,%u,%u,%u,%u,%d,(char*)capn_dyn_db%d_%d.bytes+%d,&capn_dyn_ds%d_%d,0,0};\n",
		         n, out.type, out.has_ptr_tag, out.is_list_member, out.is_composite_list,
		         out.datasz, out.ptrs, out.len, n, owner, off, n, owner);
		str_addf(expr, "&capn_dyn_dp%d", n);
	}
done:
	capn_free(&dst);
}

/* Repeated JSON keys, found as Cap'n Proto 1.4.0 finds them when it
 * builds a handler. A struct's keys are its own field names, the
 * discriminator, and the keys of each flattened struct or group with
 * that field's prefix. Two keys may match only when both come from
 * flattened members of one union. An enum's keys are its enumerant
 * names. A struct stores the result in json_dup. An enum stores a
 * negative count. The library checks a parameter binding and a list
 * element when it enters the value.
 * json_dup_walk runs once, before any file is written. It reads each
 * struct once and counts the flatten parents of each child. Then one
 * depth-first pass splits the nodes into strongly connected parts. A
 * part finishes after every part it reaches. The repeated-key bit is
 * set when any node reached through a flattened field, a group or an
 * enum repeats a key, in every declaration order. A node in a flatten
 * cycle, or one that reaches such a cycle, is tainted, and its parents
 * take none of its keys.
 * A key set is released when its last flatten
 * parent has merged it, or at once when no parent will. */
struct json_disc {
	int has;
	capn_text name;
	int name_set;
	capn_text value;
	int value_set;
};

/* s points into the schema and pre >> 1 indexes jd_pfx. The low bit of
 * pre marks a key from a flattened union member. */
struct jd_key {
	const char *s;
	int len;
	int pre;
};

/* own is set only for a prefix inside another prefix. */
struct jd_pfx {
	const char *s;
	char *own;
	int len, stamp, memo;
};

struct jd_edge {
	const char *prefix;
	int prefix_len, to;
	unsigned char flat, from_union;
};

struct jd_rec {
	struct node *n;
	struct jd_key *keys;
	struct jd_edge *edges;
	int nkeys, nedges, index, low, part, next, up, at;
	/* Flatten edges into this node whose parent has not merged yet. */
	int parents;
	unsigned char on_stack, taint, dup;
};

#define JD_CLEAN 1
#define JD_REPEATED 2
#define JD_MAP_SIZE ((size_t) 1 << 20)

/* The walk takes its memory from pages of its own and unmaps them
 * before any file is written, so the emitter sees the same heap as
 * the base generator. A block holds 2^c bytes, c in its first word,
 * and a returned block is filled with 0xa5 and reused. */
struct jd_map {
	struct jd_map *next;
	size_t size, used;
};

static struct jd_map *jd_maps;
static void *jd_free[64];
static long jd_live;
static struct jd_rec *jd_recs;
static struct jd_pfx *jd_pfx;
static int jd_nrecs, jd_caprecs, jd_npfx, jd_cappfx, jd_count, jd_stack;

static void jd_oom(void)
{
	fprintf(stderr, "out of memory\n");
	exit(2);
}

static struct jd_map *jd_map_new(size_t size)
{
#ifdef _WIN32
	struct jd_map *m = (struct jd_map *) VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT,
	                                                  PAGE_READWRITE);
#else
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	struct jd_map *m = p == MAP_FAILED ? NULL : (struct jd_map *) p;
#endif

	if (m == NULL)
		jd_oom();
	m->next = jd_maps;
	m->size = size;
	m->used = sizeof *m;
	jd_maps = m;
	return m;
}

static size_t jd_block_size(const void *q)
{
	return (size_t) 1 << ((const size_t *) q)[-1];
}

static void *jd_get(size_t n)
{
	size_t *b;
	int c = 5;

	while (c < 62 && ((size_t) 1 << c) - sizeof *b < n)
		c++;
	if (c == 62)
		jd_oom();
	if (jd_free[c] != NULL) {
		b = (size_t *) jd_free[c];
		jd_free[c] = *(void **) b;
	} else {
		size_t want = (size_t) 1 << c;

		if (jd_maps == NULL || jd_maps->size - jd_maps->used < want)
			jd_map_new(want > JD_MAP_SIZE / 2 ? want + JD_MAP_SIZE : JD_MAP_SIZE);
		b = (size_t *) ((char *) jd_maps + jd_maps->used);
		jd_maps->used += want;
	}
	*b = (size_t) c;
	jd_live++;
	return b + 1;
}

static void jd_put(void *q)
{
	size_t *b;
	int c;

	if (q == NULL)
		return;
	b = (size_t *) q - 1;
	c = (int) *b;
	memset(b, 0xa5, (size_t) 1 << c);
	*(void **) b = jd_free[c];
	jd_free[c] = b;
	jd_live--;
}

static void *jd_grow(void *p, int *cap, size_t size)
{
	void *q;

	if (*cap > INT_MAX / 2 || (size_t) (*cap + 16) * 2 > SIZE_MAX / 2 / size)
		jd_oom();
	q = jd_get((size_t) (*cap + 16) * 2 * size);
	if (p != NULL)
		memcpy(q, p, (size_t) *cap * size);
	jd_put(p);
	*cap = (int) ((jd_block_size(q) - sizeof(size_t)) / size);
	return q;
}

static void read_json_disc(struct node *n, struct json_disc *d)
{
	struct field *gf = n->n._struct.isGroup ? find_group_field(n) : NULL;
	struct Annotation ann, disc;
	capn_text jt;
	int set = 0;

	memset(d, 0, sizeof *d);
	if (gf && find_anno(gf->f.annotations, JSON_DISC_ID, &ann))
		d->has = 1;
	else if (find_anno(n->n.annotations, JSON_DISC_ID, &ann))
		d->has = 1;
	if (!d->has)
		return;
	disc = ann;
	if (anno_field_text(&disc, 0, &jt, &set) && set) {
		d->name = jt;
		d->name_set = 1;
	} else if (gf && find_anno(gf->f.annotations, JSON_FLATTEN_ID, &ann) &&
	           gf->f.name.str != NULL) {
		d->name = gf->f.name;
		d->name_set = 1;
	}
	set = 0;
	if (anno_field_text(&disc, 1, &jt, &set) && set) {
		d->value = jt;
		d->value_set = 1;
	}
}

static int json_anno_name(Annotation_list annos, capn_text *out)
{
	struct Annotation ann;

	return find_anno(annos, JSON_NAME_ID, &ann) && anno_text(&ann, out);
}

/* $Json.name when that annotation is present, otherwise the schema name. */
static int json_key_text(Annotation_list annos, capn_text schema, capn_text *out)
{
	if (json_anno_name(annos, out))
		return 1;
	if (schema.str == NULL)
		return 0;
	*out = schema;
	return 1;
}

void schema_must_read(capn_ptr p)
{
	if (p.seg != NULL && p.seg->capn != NULL && p.seg->capn->decode_err) {
		fprintf(stderr, "schema read failed\n");
		exit(1);
	}
}

static int jd_walked(struct node *n)
{
	if (n == NULL || (n->n.which != Node__struct && n->n.which != Node__enum))
		return 0;
	return reflect_file_enabled(file_of(n));
}

/* The record of n, made on first sight. json_dup_walk reads records
 * in the order they are made, so this also queues n. */
static int jd_rec_of(struct node *n)
{
	if (n->json_dup < 0)
		return -n->json_dup - 1;
	if (jd_nrecs == jd_caprecs)
		jd_recs = (struct jd_rec *) jd_grow(jd_recs, &jd_caprecs, sizeof *jd_recs);
	memset(&jd_recs[jd_nrecs], 0, sizeof *jd_recs);
	jd_recs[jd_nrecs].n = n;
	n->json_dup = -(++jd_nrecs);
	return jd_nrecs - 1;
}

static void jd_add_key(struct jd_key *keys, int *nk, capn_text t)
{
	keys[*nk].s = t.str;
	keys[*nk].len = t.len;
	keys[*nk].pre = 0;
	(*nk)++;
}

/* The node's own keys and the children the walk follows. */
static void jd_read(int r)
{
	struct node *n = jd_recs[r].n;
	struct jd_key *keys;
	struct jd_edge *edges = NULL;
	int i, nf, nk = 0, ne = 0;
	struct json_disc disc;
	capn_text jt;

	if (n->n.which == Node__enum) {
		int nenum = capn_len(n->n._enum.enumerants);

		keys = (struct jd_key *) jd_get((size_t) nenum * sizeof *keys);
		for (i = 0; i < nenum; i++) {
			struct Enumerant e;

			get_Enumerant(&e, n->n._enum.enumerants, i);
			if (json_key_text(e.annotations, e.name, &jt))
				jd_add_key(keys, &nk, jt);
		}
		schema_must_read(n->n._enum.enumerants.p);
		jd_recs[r].keys = keys;
		jd_recs[r].nkeys = nk;
		return;
	}
	nf = capn_len(n->n._struct.fields);
	keys = (struct jd_key *) jd_get((size_t) (nf + 2) * sizeof *keys);
	if (nf > 0)
		edges = (struct jd_edge *) jd_get((size_t) nf * sizeof *edges);
	read_json_disc(n, &disc);
	if (disc.name_set && disc.name.str != NULL)
		jd_add_key(keys, &nk, disc.name);
	if (disc.value_set && disc.value.str != NULL)
		jd_add_key(keys, &nk, disc.value);
	for (i = 0; i < nf; i++) {
		struct field *f = &n->fields[i];
		struct jd_edge *e = &edges[ne];
		int in_union = f->f.discriminantValue != 0xffffu;
		int j, na = capn_len(f->f.annotations), named = 0;
		struct node *to = NULL;
		struct Annotation ann, name, flat;
		struct Type t;
		int set = 0;

		if (f->f.name.str == NULL)
			continue;
		e->flat = 0;
		for (j = 0; j < na; j++) {
			get_Annotation(&ann, f->f.annotations, j);
			if (ann.id == JSON_NAME_ID && !named) {
				name = ann;
				named = 1;
			} else if (ann.id == JSON_FLATTEN_ID && !e->flat) {
				flat = ann;
				e->flat = 1;
			}
		}
		if (!e->flat && !(in_union && disc.value_set)) {
			if (named && anno_text(&name, &jt))
				jd_add_key(keys, &nk, jt);
			else
				jd_add_key(keys, &nk, f->f.name);
		}
		if (f->f.which == Field_group) {
			if (e->flat || !in_union)
				to = f->group;
		} else {
			read_Type(&t, f->f.slot.type);
			schema_must_read(f->f.slot.type.p);
			if (t.which == Type__enum)
				to = find_node(t._enum.typeId);
			else if (e->flat && t.which == Type__struct)
				to = find_node(t._struct.typeId);
		}
		if (!jd_walked(to))
			continue;
		e->to = jd_rec_of(to);
		e->from_union = (unsigned char) in_union;
		e->prefix = "";
		e->prefix_len = 0;
		if (e->flat && anno_field_text(&flat, 0, &jt, &set) && set) {
			e->prefix = jt.str;
			e->prefix_len = jt.len;
		}
		jd_recs[e->to].parents += e->flat;
		ne++;
	}
	schema_must_read(n->n._struct.fields.p);
	if (ne == 0) {
		jd_put(edges);
		edges = NULL;
	}
	jd_recs[r].keys = keys;
	jd_recs[r].nkeys = nk;
	jd_recs[r].edges = edges;
	jd_recs[r].nedges = ne;
}

static int jd_pfx_add(const char *s, char *own, int len)
{
	if (jd_npfx == jd_cappfx)
		jd_pfx = (struct jd_pfx *) jd_grow(jd_pfx, &jd_cappfx, sizeof *jd_pfx);
	jd_pfx[jd_npfx].s = own != NULL ? own : s;
	jd_pfx[jd_npfx].own = own;
	jd_pfx[jd_npfx].len = len;
	jd_pfx[jd_npfx].stamp = 0;
	jd_pfx[jd_npfx].memo = 0;
	return jd_npfx++;
}

/* The prefix of a child key seen through edge e. *base is the entry
 * for e's own prefix, made on first use, and stamps the joins. */
static int jd_join(const struct jd_edge *e, int pre, int *base)
{
	int q = pre >> 1, len, joined;
	char *own;

	if (e->prefix_len == 0)
		return q;
	if (*base == 0)
		*base = jd_pfx_add(e->prefix, NULL, e->prefix_len);
	if (q == 0)
		return *base;
	if (jd_pfx[q].stamp == *base)
		return jd_pfx[q].memo;
	if (jd_pfx[q].len > INT_MAX - e->prefix_len)
		jd_oom();
	len = e->prefix_len + jd_pfx[q].len;
	own = (char *) jd_get((size_t) len);
	memcpy(own, e->prefix, (size_t) e->prefix_len);
	memcpy(own + e->prefix_len, jd_pfx[q].s, (size_t) jd_pfx[q].len);
	joined = jd_pfx_add(NULL, own, len);
	jd_pfx[q].stamp = *base;
	jd_pfx[q].memo = joined;
	return joined;
}

/* Prefix bytes, then name bytes, compared as one string. */
static int jd_cmp(const void *a, const void *b)
{
	const struct jd_key *x = (const struct jd_key *) a;
	const struct jd_key *y = (const struct jd_key *) b;
	const struct jd_pfx *px = &jd_pfx[x->pre >> 1], *py = &jd_pfx[y->pre >> 1];
	const char *xs = px->s, *ys = py->s;
	int xl = px->len, yl = py->len, left = px->len + x->len, k, c;

	if (left != py->len + y->len)
		return left < py->len + y->len ? -1 : 1;
	for (; left > 0; left -= k, xs += k, ys += k, xl -= k, yl -= k) {
		if (xl == 0) {
			xs = x->s;
			xl = x->len;
		}
		if (yl == 0) {
			ys = y->s;
			yl = y->len;
		}
		k = xl < yl ? xl : yl;
		c = memcmp(xs, ys, (size_t) k);
		if (c != 0)
			return c;
	}
	return 0;
}

static void jd_release(struct jd_rec *d)
{
	jd_put(d->keys);
	d->keys = NULL;
	d->nkeys = 0;
}

/* Join the keys of each flattened child that is not tainted, then keep
 * one copy of each key. A child that repeats a key has released its
 * set, so it adds nothing. 1 when keys repeat. */
static int jd_merge(struct jd_rec *d)
{
	struct jd_key *all;
	size_t total = (size_t) d->nkeys;
	int i, j, k, nk, bad = 0;

	for (i = 0; i < d->nedges; i++)
		if (d->edges[i].flat && !jd_recs[d->edges[i].to].taint)
			total += (size_t) jd_recs[d->edges[i].to].nkeys;
	if (total > (size_t) INT_MAX)
		jd_oom();
	all = d->keys;
	if (total > (size_t) d->nkeys) {
		all = (struct jd_key *) jd_get(total * sizeof *all);
		memcpy(all, d->keys, (size_t) d->nkeys * sizeof *all);
	}
	nk = d->nkeys;
	for (i = 0; i < d->nedges; i++) {
		const struct jd_edge *e = &d->edges[i];
		const struct jd_rec *c = &jd_recs[e->to];
		int base = 0;

		if (!e->flat || c->taint)
			continue;
		for (k = 0; k < c->nkeys; k++) {
			all[nk] = c->keys[k];
			all[nk++].pre = jd_join(e, c->keys[k].pre, &base) << 1 | e->from_union;
		}
	}
	qsort(all, (size_t) nk, sizeof *all, jd_cmp);
	for (i = 0, j = 0; i < nk; i = k) {
		int union_only = all[i].pre & 1;

		for (k = i + 1; k < nk && jd_cmp(&all[i], &all[k]) == 0; k++)
			union_only &= all[k].pre & 1;
		if (k - i > 1 && !union_only)
			bad = 1;
		all[j++] = all[i];
	}
	if (all != d->keys)
		jd_put(d->keys);
	d->keys = all;
	d->nkeys = j;
	return bad;
}

/* Pop one strongly connected part. Every node it reaches outside the
 * part has finished, so every declaration order gives the same result. */
static void jd_finish(int root)
{
	int m, members = -1, i, cyc = 0, dup = 0, part = root + 1;

	do {
		m = jd_stack;
		jd_stack = jd_recs[m].next;
		jd_recs[m].on_stack = 0;
		jd_recs[m].part = part;
		jd_recs[m].next = members;
		members = m;
	} while (m != root);
	for (m = members; m >= 0; m = jd_recs[m].next)
		for (i = 0; i < jd_recs[m].nedges; i++)
			if (jd_recs[jd_recs[m].edges[i].to].part == part)
				cyc = 1;
	for (m = members; m >= 0; m = jd_recs[m].next)
		jd_recs[m].taint = (unsigned char) cyc;
	for (m = members; m >= 0; m = jd_recs[m].next) {
		struct jd_rec *d = &jd_recs[m];

		for (i = 0; i < d->nedges; i++) {
			const struct jd_rec *c = &jd_recs[d->edges[i].to];

			if (c->part != part) {
				d->taint |= c->taint;
				dup |= c->dup;
			}
		}
		dup |= jd_merge(d);
	}
	for (m = members; m >= 0; m = jd_recs[m].next) {
		struct jd_rec *d = &jd_recs[m];

		for (i = 0; i < d->nedges; i++) {
			struct jd_rec *c = &jd_recs[d->edges[i].to];

			if (d->edges[i].flat && c->part != part && --c->parents == 0)
				jd_release(c);
		}
		jd_put(d->edges);
		d->edges = NULL;
		d->nedges = 0;
		d->dup = (unsigned char) dup;
	}
	for (m = members; m >= 0; m = jd_recs[m].next)
		if (jd_recs[m].taint || dup || jd_recs[m].parents == 0)
			jd_release(&jd_recs[m]);
}

static void jd_open(int r, int up)
{
	jd_recs[r].index = jd_recs[r].low = ++jd_count;
	jd_recs[r].next = jd_stack;
	jd_recs[r].on_stack = 1;
	jd_recs[r].up = up;
	jd_stack = r;
}

/* Depth first without recursion: a long flatten chain would otherwise
 * leave a stack frame per struct resident. */
static void jd_visit(int r)
{
	jd_open(r, -1);
	while (r >= 0) {
		struct jd_rec *d = &jd_recs[r];
		int up = d->up;

		if (d->at < d->nedges) {
			int to = d->edges[d->at++].to;

			if (jd_recs[to].index == 0) {
				jd_open(to, r);
				r = to;
			} else if (jd_recs[to].on_stack && jd_recs[to].index < d->low) {
				d->low = jd_recs[to].index;
			}
			continue;
		}
		if (d->low == d->index)
			jd_finish(r);
		if (up >= 0 && jd_recs[r].low < jd_recs[up].low)
			jd_recs[up].low = jd_recs[r].low;
		r = up;
	}
}

static void jd_root(struct node *n)
{
	int i;

	if (!jd_walked(n))
		return;
	jd_rec_of(n);
	if (n->n.which == Node__struct)
		for (i = 0; i < capn_len(n->n._struct.fields); i++)
			if (n->fields[i].group != NULL)
				jd_root(n->fields[i].group);
}

void json_dup_walk(struct node *files)
{
	struct node *f, *n;
	int i;

	for (f = files; f != NULL; f = f->next)
		if (reflect_file_enabled(f))
			for (n = f->file_nodes; n != NULL; n = n->next_file_node)
				jd_root(n);
	if (jd_nrecs == 0)
		return;
	jd_pfx_add("", NULL, 0);
	for (i = 0; i < jd_nrecs; i++)
		jd_read(i);
	jd_stack = -1;
	for (i = 0; i < jd_nrecs; i++)
		if (jd_recs[i].index == 0)
			jd_visit(i);
	for (i = 0; i < jd_nrecs; i++)
		jd_recs[i].n->json_dup = jd_recs[i].dup ? JD_REPEATED : JD_CLEAN;
	for (i = 0; i < jd_npfx; i++)
		jd_put(jd_pfx[i].own);
	jd_put(jd_pfx);
	jd_put(jd_recs);
	if (jd_live != 0) {
		fprintf(stderr, "repeated key walk kept %ld blocks\n", jd_live);
		exit(2);
	}
	while (jd_maps != NULL) {
		struct jd_map *m = jd_maps;

		jd_maps = m->next;
#ifdef _WIN32
		VirtualFree(m, 0, MEM_RELEASE);
#else
		munmap(m, m->size);
#endif
	}
	memset(jd_free, 0, sizeof jd_free);
	jd_recs = NULL;
	jd_pfx = NULL;
	jd_nrecs = jd_caprecs = jd_npfx = jd_cappfx = jd_count = 0;
}

static int json_dup_node(struct node *n)
{
	return n->json_dup == JD_REPEATED;
}

static void emit_struct_forward(struct str *out, struct node *n, int group) {
	if (group) {
		str_addf(out, "static const struct capn_dyn_struct capn_dyn_g%" PRIx64 ";\n", n->n.id);
	}
}

static void emit_struct(struct str *src, struct node *n, int group) {
	struct str pre = STR_INIT;
	struct str fields = STR_INIT;
	int i, nf = capn_len(n->n._struct.fields);
	const char *name = n->n.displayName.str + n->n.displayNamePrefixLength;
	/* A struct with repeated keys keeps the base names: an empty name
	 * stays unset. Encode and decode reject it, and a path that reaches
	 * it without that check reads it as the base did. */
	int dup = json_dup_node(n);

	/* Schema order, which is ordinal order: C++ prints fields in it. */
	for (i = 0; i < nf; i++) {
		struct Field sf;
		struct field *f;
		struct str lit = STR_INIT;
		struct str tb = STR_INIT;
		const char *dtext = "NULL";
		struct str dtbuf = STR_INIT;
		struct str dexpr = STR_INIT;
		struct str jnbuf = STR_INIT, jpbuf = STR_INIT;
		const char *jname = "NULL";
		const char *jprefix = "NULL";
		int jflatten = 0, jdata = 0;
		uint64_t bits = 0;
		int dlen = 0;
		unsigned is_group = 0;
		uint32_t offset = 0;
		struct Annotation ann;
		capn_text jt;

		get_Field(&sf, n->n._struct.fields, i);
		f = &n->fields[sf.codeOrder];
		if (f->f.which == Field_group) {
			is_group = 1;
			strf(&tb, "&capn_dyn_g%" PRIx64, f->f.group.typeId);
			str_addf(&lit, "{CAPN_DYN_STRUCT, %s, NULL, NULL, NULL, 0ull, 0u}", tb.str);
		} else {
			struct Type t;
			struct Value v;
			emit_type(&pre, &lit, f->f.slot.type);
			read_Type(&t, f->f.slot.type);
			read_Value(&v, f->f.slot.defaultValue);
			bits = default_bits(&t, &v);
			offset = f->f.slot.offset;
			str_addf(&dexpr, "NULL");
			if (t.which == Type_text && v.which == Value_text && v.text.len > 0) {
				capn_ptr none = {CAPN_NULL};
				add_cstr(&dtbuf, v.text.str, v.text.len);
				dtext = dtbuf.str;
				dlen = v.text.len;
				emit_default_ptr(&pre, &dexpr, 1, v.text, none);
			} else if (t.which == Type_data && v.which == Value_data && v.data.p.type != CAPN_NULL) {
				capn_text none = {0, "", NULL};
				emit_default_ptr(&pre, &dexpr, 0, none, v.data.p);
			} else if (t.which == Type__list && v.which == Value__list && v._list.type != CAPN_NULL) {
				capn_text none = {0, "", NULL};
				emit_default_ptr(&pre, &dexpr, 0, none, v._list);
			} else if (t.which == Type__struct && v.which == Value__struct && v._struct.type != CAPN_NULL) {
				capn_text none = {0, "", NULL};
				emit_default_ptr(&pre, &dexpr, 0, none, v._struct);
			}
		}

		if (find_anno(f->f.annotations, JSON_NAME_ID, &ann) && anno_text(&ann, &jt) &&
		    (jt.len > 0 || !dup)) {
			add_cstr(&jnbuf, jt.str, jt.len);
			jname = jnbuf.str;
		}
		if (find_anno(f->f.annotations, JSON_FLATTEN_ID, &ann)) {
			int set = 0;

			jflatten = 1;
			/* The flatten bit stays set when the target can reach itself.
			 * A schema cycle leaves the field flat.
			 * Encode cuts a pointer that returns to a struct already
			 * on the message path, and an acyclic message stays flat. */
			if (anno_field_text(&ann, 0, &jt, &set) && set && jt.len > 0) {
				add_cstr(&jpbuf, jt.str, jt.len);
				jprefix = jpbuf.str;
			}
		}
		if (find_anno(f->f.annotations, JSON_BASE64_ID, &ann))
			jdata = 1;
		else if (find_anno(f->f.annotations, JSON_HEX_ID, &ann))
			jdata = 2;

		str_addf(&fields, "\t{");
		add_cstr(&fields, f->f.name.str, f->f.name.len);
		str_addf(&fields, ", %s, %" PRIu32 "u, %uu, %u, 0x%" PRIx64 "ull, %s, %d, %s, %d, %s, %d, %s},\n",
				lit.str, offset, (unsigned) f->f.discriminantValue, is_group, bits, dtext, dlen,
				jname, jflatten, jprefix, jdata, dexpr.str ? dexpr.str : "NULL");
		str_release(&lit);
		str_release(&tb);
		str_release(&dtbuf);
		str_release(&dexpr);
		str_release(&jnbuf);
		str_release(&jpbuf);
	}

	if (nf == 0) {
		/* ISO C has no empty initialiser list; keep one inert entry that
		 * nfields excludes. */
		str_addf(&fields, "\t{\"\", {CAPN_DYN_VOID, NULL, NULL, NULL, NULL, 0ull, 0u}, 0u, 0xffffu, 0, 0ull, NULL, 0, NULL, 0, NULL, 0, NULL}\n");
	}

	str_addf(src, "%s", pre.str);
	str_addf(src, "static const struct capn_dyn_field capn_dyn_f%" PRIx64 "[] = {\n%s};\n", n->n.id, fields.str);
	if (group) {
		str_addf(src, "static const struct capn_dyn_struct capn_dyn_g%" PRIx64 " = {", n->n.id);
	} else {
		str_addf(src, "const struct capn_dyn_struct %s_dyn = {", n->name.str);
	}
	add_cstr(src, name, (int) strlen(name));
	{
		struct field *gf = group ? find_group_field(n) : NULL;
		struct Annotation ann;
		struct str dname = STR_INIT, dval = STR_INIT;
		const char *dn = "NULL", *dv = "NULL";
		int has_disc = 0;
		capn_text jt;
		int set = 0;

		if (gf && find_anno(gf->f.annotations, JSON_DISC_ID, &ann))
			has_disc = 1;
		else if (find_anno(n->n.annotations, JSON_DISC_ID, &ann))
			has_disc = 1;
		if (has_disc) {
			struct Annotation disc = ann;
			if (anno_field_text(&disc, 0, &jt, &set) && set && (jt.len > 0 || !dup)) {
				add_cstr(&dname, jt.str, jt.len);
				dn = dname.str;
			} else if (gf && find_anno(gf->f.annotations, JSON_FLATTEN_ID, &ann)) {
				add_cstr(&dname, gf->f.name.str, gf->f.name.len);
				dn = dname.str;
			}
			set = 0;
			if (anno_field_text(&disc, 1, &jt, &set) && set && (jt.len > 0 || !dup)) {
				add_cstr(&dval, jt.str, jt.len);
				dv = dval.str;
			}
		}
		str_addf(src, ", 0x%" PRIx64 "ull, %u, %u, %u, %" PRIu32 "u, %d, "
		         "capn_dyn_f%" PRIx64 ", %s, %s, %d, %d};\n\n",
				n->n.id, (unsigned) n->n._struct.dataWordCount, (unsigned) n->n._struct.pointerCount,
				(unsigned) n->n._struct.discriminantCount, (uint32_t) n->n._struct.discriminantOffset,
				nf, n->n.id, dn, dv, has_disc, dup ? 1 : 0);
		str_release(&dname);
		str_release(&dval);
	}
	str_release(&pre);
	str_release(&fields);
}

static void emit_enum(struct str *src, struct node *n) {
	int i, ne = capn_len(n->n._enum.enumerants);
	int any_json = 0;
	const char *name = n->n.displayName.str + n->n.displayNamePrefixLength;
	struct str jnames = STR_INIT;
	int dup = json_dup_node(n);

	str_addf(src, "static const char *const capn_dyn_e%" PRIx64 "[] = {\n", n->n.id);
	for (i = 0; i < ne; i++) {
		struct Enumerant e;
		struct Annotation ann;
		capn_text jt;
		get_Enumerant(&e, n->n._enum.enumerants, i);
		str_addf(src, "\t");
		add_cstr(src, e.name.str, e.name.len);
		str_addf(src, ",\n");
		str_addf(&jnames, "\t");
		if (find_anno(e.annotations, JSON_NAME_ID, &ann) && anno_text(&ann, &jt) &&
		    (jt.len > 0 || !dup)) {
			add_cstr(&jnames, jt.str, jt.len);
			any_json = 1;
		} else {
			str_addf(&jnames, "NULL");
		}
		str_addf(&jnames, ",\n");
	}
	if (ne == 0)
		str_addf(src, "\tNULL\n");
	str_addf(src, "};\n");
	if (any_json) {
		str_addf(src, "static const char *const capn_dyn_ej%" PRIx64 "[] = {\n%s};\n",
		         n->n.id, jnames.str);
	}
	ne = dup ? -ne : ne;
	str_addf(src, "const struct capn_dyn_enum %s_dyn = {", n->name.str);
	add_cstr(src, name, (int) strlen(name));
	if (any_json)
		str_addf(src, ", 0x%" PRIx64 "ull, %d, capn_dyn_e%" PRIx64 ", capn_dyn_ej%" PRIx64 "};\n\n",
		         n->n.id, ne, n->n.id, n->n.id);
	else
		str_addf(src, ", 0x%" PRIx64 "ull, %d, capn_dyn_e%" PRIx64 ", NULL};\n\n",
		         n->n.id, ne, n->n.id);
	str_release(&jnames);
}

static void collect_groups(struct node *n, struct node ***list, int *count, int *cap) {
	int i, nf = capn_len(n->n._struct.fields);
	for (i = 0; i < nf; i++) {
		if (n->fields[i].group) {
			struct node *g = n->fields[i].group;
			struct node **grown;
			int next;
			if (*count == *cap) {
				if (*cap > INT_MAX / 2)
					return;
				next = *cap ? *cap * 2 : 16;
				if ((size_t) next > SIZE_MAX / sizeof(**list))
					return;
				grown = realloc(*list, (size_t) next * sizeof(**list));
				if (grown == NULL)
					return;
				*list = grown;
				*cap = next;
			}
			(*list)[(*count)++] = g;
			collect_groups(g, list, count, cap);
		}
	}
}

void declare_reflect(capnp_ctx_t *ctx, struct node *file_node) {
	struct node *n;
	str_addf(ctx->HDR, "\n");
	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__struct && !n->n._struct.isGroup) {
			str_addf(ctx->HDR, "extern const struct capn_dyn_struct %s_dyn;\n", n->name.str);
		} else if (n->n.which == Node__enum) {
			str_addf(ctx->HDR, "extern const struct capn_dyn_enum %s_dyn;\n", n->name.str);
		}
	}
}

void define_reflect(capnp_ctx_t *ctx, struct node *file_node) {
	struct node *n;
	struct node **groups = NULL;
	int ngroups = 0, cap = 0, i;

	g_tcount = 0;
	g_dcount = 0;

	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__struct && !n->n._struct.isGroup)
			collect_groups(n, &groups, &ngroups, &cap);
	}

	/* Everything refers to everything, so declare before defining. */
	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__struct && !n->n._struct.isGroup)
			str_addf(ctx->SRC, "extern const struct capn_dyn_struct %s_dyn;\n", n->name.str);
		else if (n->n.which == Node__enum)
			str_addf(ctx->SRC, "extern const struct capn_dyn_enum %s_dyn;\n", n->name.str);
	}
	for (i = 0; i < ngroups; i++)
		emit_struct_forward(ctx->SRC, groups[i], 1);
	str_addf(ctx->SRC, "\n");

	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__enum)
			emit_enum(ctx->SRC, n);
	}
	for (i = 0; i < ngroups; i++)
		emit_struct(ctx->SRC, groups[i], 1);
	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__struct && !n->n._struct.isGroup)
			emit_struct(ctx->SRC, n, 0);
	}
	free(groups);
}
