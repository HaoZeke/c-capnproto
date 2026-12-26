/* capn-dyn.c - reflection, text and JSON over generated descriptors.
 * See capn-dyn.h.
 * capn.c includes this file. The JSON reader calls stay in that
 * translation unit. A nesting, hard, or traversal stop is an argument
 * of the static reader. decode_err stays 0 or 1. */
#ifdef CAPN_DYN_INCLUDED

#include "capn-dyn.h"
#include "capnp_priv.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct capn_jstate;
struct sb;
struct vnode;
struct pctx;
struct piece;

/* One entered struct. */
struct capn_json_path {
	const void *data;
	const struct capn_json_path *up;
};
struct capn_json_count;
struct capn_json_zero;
struct oa;
struct sb;
struct jctx;
struct frame;
struct dv;
struct capn_dyn_struct;
struct capn_dyn_field;
struct capn_dyn_enum;
struct capn_dyn_type;


struct capn_dyn_field;
struct capn_dyn_struct;
struct capn_dyn_type;
struct capn_dyn_scope;


static int json_field_has(const struct capn_dyn_struct *s, const capn_ptr *st,
                               const struct capn_dyn_field *f, int kind,
                               struct capn_jstate *js);
static int capn_json_flatten_ok(const struct capn_dyn_field *f,
                                const struct capn_dyn_type *rt);

static int is_pointer_kind(int kind);
static int capn_ptr_nonnull(const capn_ptr *p, int off, struct capn_jstate *js);
static int capn_json_word_zero(const capn_ptr *st, unsigned off,
                              struct capn_jstate *js);
static int capn_json_near_word(const capn_ptr *st, unsigned off);

static void sb_fmt(struct sb *b, const char *fmt, ...);
static void sb_add(struct sb *b, const char *s, size_t n);
static void sb_str(struct sb *b, const char *s);
static void sb_spaces(struct sb *b, int n);
static void sb_reserve(struct sb *b, size_t n);
static int field_names_clash(struct capn_jstate *js, struct sb *b,
                             const struct capn_dyn_struct *s, int *joins);
static int clash_recall(struct capn_jstate *js, const struct capn_dyn_struct *s,
                        int *rc, int *joins);
static int clash_put(struct capn_jstate *js, const struct capn_dyn_struct *s,
                     int rc, int joins);
static int field_joins(const struct capn_dyn_struct *s);
static void key_release(struct capn_jstate *js, uint32_t base);
static int null_self_flat(const capn_ptr *p, const struct capn_dyn_struct *s);
static int flatten_cycles(struct capn_jstate *js, const struct capn_dyn_struct *target,
                         const struct capn_dyn_struct *parent);
static int group_flat_blocked(struct capn_jstate *js, const struct capn_dyn_struct *target,
                              const struct capn_dyn_struct *parent);
static const char *field_key(const struct capn_dyn_field *f, int annotated);
static const char *capn_json_enum_name(const struct capn_dyn_enum *en, int i);
static int capn_json_enum_pick(const struct capn_dyn_enum *en, uint64_t bits,
                               int plain, const char **name);
static int perr(struct pctx *c, int off, const char *fmt, ...);
static void pieces_free(struct piece *p, int n);
static int list_elem_is_param(const struct capn_dyn_type *t);
static int capn_json_enum_collide(const struct capn_dyn_enum *en);
static int capn_json_names_collide(const struct capn_dyn_enum *en, int n);
static int capn_json_ann_bad(const struct capn_dyn_type *t);
static void sb_double(struct sb *b, double v);
static void json_float(struct sb *b, double d);

/* One flatten piece. up is the outer chain. s is this field's prefix.
 * The node lives on the frame that calls the child. The bytes stay
 * the descriptor strings. */
struct capn_json_pre {
	const struct capn_json_pre *up;
	const char *s;
};

static int key_note(struct capn_jstate *js, const char *ext, size_t off,
                    int is_dup);

struct key_frame;

static void key_open(struct capn_jstate *js, struct key_frame *f, int joins);
static void json_value(struct jctx *j, const struct capn_dyn_type *t,
                       const struct frame *fr, struct dv *v,
                       const struct capn_json_path *path,
                       const struct capn_json_zero *zeros);
static int json_fields_at(struct jctx *j, const struct capn_dyn_struct *s,
                          capn_ptr *st, const struct frame *fr,
                          const struct capn_json_pre *prefix, int first,
                          const struct capn_json_path *path,
                          const struct capn_json_zero *zeros, int local,
                          const struct capn_dyn_struct *group_parent);
static struct piece piece_from_sb(struct sb *b);
static void json_escape(struct sb *b, const char *p, int len);
static void capn_json_struct(struct jctx *j, const struct capn_dyn_struct *s,
                             capn_ptr *st, const struct frame *fr,
                             const struct capn_json_path *path,
                             const struct capn_json_zero *zeros);
static struct piece capn_json_leaf(struct capn_jstate *js, const struct capn_dyn_type *t,
                                   const struct frame *fr, struct dv *v);
static void enter_struct(struct frame *nf, const struct capn_dyn_type *t,
                            const struct frame *fr);
static int capn_json_failed(const struct capn_jstate *js);
static int capn_json_plain(const struct capn_jstate *js);
static int capn_json_cycle(struct capn_jstate *js, const capn_ptr *parent,
                           const capn_ptr *child, int annotated_flatten,
                           int schema_ptrs);
static int capn_json_word_zero(const capn_ptr *st, unsigned off,
                              struct capn_jstate *js);
static int capn_json_plain_count(const struct capn_dyn_struct *s, capn_ptr *st,
                                 const struct capn_dyn_field *f, int active,
                                 const void *fr, struct capn_jstate *js);
static int capn_json_count_enter(const capn_ptr *st, const void *fr,
                                 const struct capn_json_count *up,
                                 struct capn_json_count *node,
                                 struct capn_jstate *js, int schema_ptrs);
static int capn_json_zero_ptr(struct capn_jstate *js,
                              const struct capn_dyn_struct *s, capn_ptr *out);
static int capn_json_zero_seen(const struct capn_jstate *js,
                               const struct capn_json_zero *z, const void *s);
static int capn_json_count_leave(const struct capn_json_count *up, int n,
                                 struct capn_jstate *js);
static void capn_dyn_read_field(capn_ptr st, const struct capn_dyn_field *f,
                                const struct capn_dyn_type *rt,
                                const struct frame *fr, struct dv *v,
                                struct capn_jstate *js);

/* --- reflection ---------------------------------------------------- */

const struct capn_dyn_field *capn_dyn_find_field(const struct capn_dyn_struct *s,
                                                 const char *name)
{
	int i;
	for (i = 0; i < s->nfields; i++)
		if (strcmp(s->fields[i].name, name) == 0)
			return &s->fields[i];
	return NULL;
}

int capn_dyn_which(const struct capn_dyn_struct *s, capn_ptr st)
{
	if (s->union_count == 0)
		return -1;
	capn_resolve(&st);
	return capn_read16(st, 2 * (int) s->union_offset);
}

int capn_dyn_is_active(const struct capn_dyn_struct *s, capn_ptr st,
                       const struct capn_dyn_field *f)
{
	if (f->discriminant == CAPN_DYN_NO_DISCRIMINANT)
		return 1;
	return capn_dyn_which(s, st) == (int) f->discriminant;
}

static int scalar_width(int kind)
{
	switch (kind) {
	case CAPN_DYN_BOOL: return 1;
	case CAPN_DYN_INT8: case CAPN_DYN_UINT8: return 8;
	case CAPN_DYN_INT16: case CAPN_DYN_UINT16: case CAPN_DYN_ENUM: return 16;
	case CAPN_DYN_INT32: case CAPN_DYN_UINT32: case CAPN_DYN_FLOAT32: return 32;
	case CAPN_DYN_INT64: case CAPN_DYN_UINT64: case CAPN_DYN_FLOAT64: return 64;
	default: return 0;
	}
}

static uint64_t read_scalar(capn_ptr st, int kind, uint32_t offset)
{
	switch (scalar_width(kind)) {
	case 1: return (capn_read8(st, (int) (offset / 8)) >> (offset % 8)) & 1u;
	case 8: return capn_read8(st, (int) offset);
	case 16: return capn_read16(st, (int) offset * 2);
	case 32: return capn_read32(st, (int) offset * 4);
	case 64: return capn_read64(st, (int) offset * 8);
	default: return 0;
	}
}

uint64_t capn_dyn_get_bits(capn_ptr st, const struct capn_dyn_field *f)
{
	capn_resolve(&st);
	return read_scalar(st, f->type.kind, f->offset) ^ f->default_bits;
}

int capn_dyn_set_bits(capn_ptr st, const struct capn_dyn_field *f, uint64_t bits)
{
	uint64_t raw = bits ^ f->default_bits;
	capn_resolve(&st);
	switch (scalar_width(f->type.kind)) {
	case 1: return capn_write1(st, (int) f->offset, (int) (raw & 1));
	case 8: return capn_write8(st, (int) f->offset, (uint8_t) raw);
	case 16: return capn_write16(st, (int) f->offset * 2, (uint16_t) raw);
	case 32: return capn_write32(st, (int) f->offset * 4, (uint32_t) raw);
	case 64: return capn_write64(st, (int) f->offset * 8, raw);
	default: return 0; /* Void has no storage */
	}
}

int capn_dyn_set_which(const struct capn_dyn_struct *s, capn_ptr st,
                       const struct capn_dyn_field *f)
{
	if (f->discriminant == CAPN_DYN_NO_DISCRIMINANT || s->union_count == 0)
		return -1;
	capn_resolve(&st);
	return capn_write16(st, 2 * (int) s->union_offset, (uint16_t) f->discriminant);
}

static capn_ptr wire_ptr(capn_ptr st, const struct capn_dyn_field *f)
{
	return capn_getp(st, (int) f->offset, 1);
}

/* Element size for capn_resolve_list. A struct element is -1: C++ reads
 * List(Struct) with readListPointer(INLINE_COMPOSITE), which is
 * capn_resolve_struct_list here. An unresolved parameter is -2: the
 * brand binds it before the size check. */
static int dyn_list_elem(const struct capn_dyn_type *elem)
{
	if (elem == NULL)
		return CAPN_ELEM_POINTER;
	switch (elem->kind) {
	case CAPN_DYN_VOID:
		return CAPN_ELEM_VOID;
	case CAPN_DYN_BOOL:
		return CAPN_ELEM_BIT;
	case CAPN_DYN_INT8:
	case CAPN_DYN_UINT8:
		return CAPN_ELEM_BYTE;
	case CAPN_DYN_INT16:
	case CAPN_DYN_UINT16:
	case CAPN_DYN_ENUM:
		return CAPN_ELEM_2_BYTES;
	case CAPN_DYN_INT32:
	case CAPN_DYN_UINT32:
	case CAPN_DYN_FLOAT32:
		return CAPN_ELEM_4_BYTES;
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT64:
		return CAPN_ELEM_8_BYTES;
	case CAPN_DYN_STRUCT:
		return -1;
	case CAPN_DYN_PARAM:
		return -2;
	default:
		return CAPN_ELEM_POINTER;
	}
}

/* layout.c++ readStructPointer / readListPointer / readCapabilityPointer.
 * A pointer of the wrong kind sets decode_err and becomes null. */
static void check_dyn_ptr(capn_ptr *p, const struct capn_dyn_type *t)
{
	int elem;

	if (p == NULL || t == NULL || p->type == CAPN_NULL)
		return;
	switch (t->kind) {
	case CAPN_DYN_STRUCT:
		capn_resolve_struct(p);
		break;
	case CAPN_DYN_INTERFACE:
		capn_resolve_interface(p);
		break;
	case CAPN_DYN_LIST:
		elem = dyn_list_elem(t->elem);
		/* -2: the element is still a parameter. layout.c++:2332
		 * sizes the list from the bound type. A pointer-element
		 * check drops a composite list with no pointers. */
		if (elem < -1)
			break;
		if (elem < 0)
			capn_resolve_struct_list(p);
		else
			capn_resolve_list(p, elem);
		break;
	case CAPN_DYN_TEXT:
	case CAPN_DYN_DATA:
		if (p->type != CAPN_LIST || p->datasz != 1) {
			if (p->seg && p->seg->capn)
				p->seg->capn->decode_err = 1;
			memset(p, 0, sizeof *p);
		}
		break;
	default:
		break;
	}
}

capn_ptr capn_dyn_get_ptr(capn_ptr st, const struct capn_dyn_field *f)
{
	capn_ptr p = wire_ptr(st, f);
	if (p.type == CAPN_NULL && f->default_ptr != NULL)
		return *f->default_ptr;
	if (f->type.kind != CAPN_DYN_PARAM)
		check_dyn_ptr(&p, &f->type);
	return p;
}

capn_text capn_dyn_get_text(capn_ptr st, const struct capn_dyn_field *f)
{
	capn_text def;
	def.str = f->default_text ? f->default_text : "";
	def.len = f->default_text ? f->default_text_len : 0;
	def.seg = NULL;
	return capn_get_text(st, (int) f->offset, def);
}

int capn_dyn_has(const struct capn_dyn_struct *s, capn_ptr st,
                 const struct capn_dyn_field *f)
{
	if (!capn_dyn_is_active(s, st, f))
		return 0;
	switch (f->type.kind) {
	case CAPN_DYN_TEXT:
	case CAPN_DYN_DATA:
	case CAPN_DYN_LIST:
	case CAPN_DYN_INTERFACE:
	case CAPN_DYN_ANYPOINTER:
	case CAPN_DYN_PARAM:
		return wire_ptr(st, f).type != CAPN_NULL;
	case CAPN_DYN_STRUCT:
		if (f->is_group)
			return 1;
		return wire_ptr(st, f).type != CAPN_NULL;
	default:
		return 1;
	}
}

double capn_dyn_bits_to_f64(const struct capn_dyn_field *f, uint64_t bits)
{
	if (f->type.kind == CAPN_DYN_FLOAT32)
		return capn_to_f32((uint32_t) bits);
	return capn_to_f64(bits);
}

int64_t capn_dyn_bits_to_i64(const struct capn_dyn_field *f, uint64_t bits)
{
	switch (f->type.kind) {
	case CAPN_DYN_INT8: return (int8_t) bits;
	case CAPN_DYN_INT16: return (int16_t) bits;
	case CAPN_DYN_INT32: return (int32_t) bits;
	default: return (int64_t) bits;
	}
}

/* --- output buffer --------------------------------------------------- */

static char *empty_string(void)
{
	char *p = (char *) malloc(1);
	if (p)
		*p = '\0';
	return p;
}

struct capn_jstate;

/* One JSON buffer for an encode.
 * The bytes live until the caller frees buf. */
struct sb {
	char *buf;
	size_t len, cap;
	int err;
	struct capn_jstate *own;
};

/* %g as KJ writes it: the exponent keeps its zero padding but loses '+',
 * and the shortest of 15 and 17 significant digits that round-trips. */
static void sb_double(struct sb *b, double v)
{
	char tmp[64], out[64];
	char *e, *w;

	if (isnan(v)) {
		sb_str(b, "nan");
		return;
	}
	if (isinf(v)) {
		sb_str(b, v < 0 ? "-inf" : "inf");
		return;
	}
	snprintf(tmp, sizeof tmp, "%.15g", v);
	if (strtod(tmp, NULL) != v)
		snprintf(tmp, sizeof tmp, "%.17g", v);
	e = strchr(tmp, 'e');
	w = out;
	for (char *r = tmp; *r; r++) {
		if (e != NULL && r == e + 1 && *r == '+')
			continue;
		*w++ = *r;
	}
	*w = '\0';
	sb_str(b, out);
}

static void sb_float(struct sb *b, float v)
{
	char tmp[64], out[64];
	char *e, *w;

	if (isnan(v)) {
		sb_str(b, "nan");
		return;
	}
	if (isinf(v)) {
		sb_str(b, v < 0 ? "-inf" : "inf");
		return;
	}
	/* Six digits when they read back as the same float, else eight;
	 * denormals always take eight, which is what the reference prints. */
	snprintf(tmp, sizeof tmp, "%.6g", (double) v);
	if (strtof(tmp, NULL) != v || (v != 0 && fabsf(v) < 1.17549435e-38f))
		snprintf(tmp, sizeof tmp, "%.8g", (double) v);
	e = strchr(tmp, 'e');
	w = out;
	for (char *r = tmp; *r; r++) {
		if (e != NULL && r == e + 1 && *r == '+')
			continue;
		*w++ = *r;
	}
	*w = '\0';
	sb_str(b, out);
}

/* --- generic parameters ----------------------------------------------- */

/* The bindings in force at some point of a walk down a message. */
struct frame {
	const struct capn_dyn_scope *scopes;
	int n;
	const struct frame *parent;
};

static const struct capn_dyn_type any_type = {
	CAPN_DYN_ANYPOINTER, NULL, NULL, NULL, NULL, 0, 0
};

/* Replace a parameter by what the frames bind it to, until a concrete
 * type remains. A parameter nothing binds is AnyPointer. `*frp` becomes
 * the frame the returned type is to be read in. */
static const struct capn_dyn_type *resolve(const struct capn_dyn_type *t,
                                           const struct frame **frp)
{
	const struct frame *fr = *frp;
	int guard = 0;

	while (t->kind == CAPN_DYN_PARAM) {
		const struct capn_dyn_type *bound = NULL;
		const struct frame *at = NULL, *f;
		int k;

		if (++guard > 64)
			return &any_type;
		for (f = fr; f != NULL && bound == NULL; f = f->parent) {
			for (k = 0; k < f->n; k++) {
				const struct capn_dyn_scope *sc = &f->scopes[k];
				if (sc->scope_id != t->scope_id || sc->inherit)
					continue;
				if (t->index < (uint32_t) sc->nparams) {
					bound = &sc->params[t->index];
					at = f->parent;
				}
				break;
			}
		}
		if (bound == NULL)
			return &any_type;
		t = bound;
		fr = at;
	}
	*frp = fr;
	return t;
}

/* Names, the memo, keys, and the path share one probe and one delete.
 * The first name, the first memo entry, and the first path struct
 * stay outside the table. own is allocated for a key table. gen is
 * the key generation. A rehash seats into the new arrays and frees
 * the old ones. kind 0 is unbound, 1 is pointer identity, 2 is a
 * string, 3 is a key, 4 is the memo. The path set is pointer
 * identity. */
struct oa {
	const void **k;
	unsigned char *tag;
	const void **own;
	size_t *gen;
	struct sb *doc;
	unsigned *hsh;
	uint32_t *ix;
	uint32_t *at;
	size_t n;
	size_t cap;
	uint32_t own_n;
	int kind;
};

struct oa_blk {
	const void **k;
	unsigned char *tag;
	size_t *gen;
	unsigned *hsh;
	uint32_t *ix;
	uint32_t *at;
	const void **own;
};

struct oa_hit {
	size_t slot;
	unsigned mixed;
	int found;
};

struct oa_res {
	ptrdiff_t slot;
	int prev;
};

enum { OA_PTR = 1, OA_STR = 2, OA_KEY = 3, OA_FLAT = 4 };

static struct oa_hit oa_probe(struct oa *t, const void *key, size_t gen);
static struct oa_res oa_enter(struct oa *t, const void *key, int tag, size_t gen);
static void oa_del(struct oa *t, size_t slot);
static void oa_bind(struct oa *t, int text);

/* The one key recorded before the table exists. */
struct kone {
	const char *ext;
	size_t off;
	uint8_t meta;
	size_t gen;
	int on;
};

/* One encode owns this state. The entry point keeps it in enc_ws.
 * plain selects plain naming.
 * bad fails the encode.
 * oom is an allocator failure.
 * A count frame records the struct bytes, the calling frame, and the parent count.
 * A null struct image records its type beside the parent image type.
 * A nested null arm of a type on that chain writes the scalar fields and stops.
 * Hold prints its integer that way. */
struct capn_jstate {
	/* First struct on this walk. A second struct allocates the set. */
	const void *path_one;
	struct oa path;
	int plain;
	int bad;
	int oom;
	/* 2: the pointer is outside the message. 3: traversal stop.
	 * decode_err stays 0 or 1. The encoder drops the document. */
	int stop;
	/* 1 when an active union arm hits the nesting stop.
	 * The document is dropped after both field walks. */
	int union_cut;
	/* 1 while a plain field count is in progress. */
	int count_busy;
	/* Points at the encoder cycle flag. 0 follows the child. 1 is a back edge. */
	int *cycle;
	/* Nonzero while keys come from a flatten target that can cycle.
	 * Those keys may repeat a name already in the object. */
	int dup_ok;
	/* Field names of the struct under check. One table for the encode. */
	struct oa names;
	/* Joined keys. One table for the encode. Offsets or sealed pointers. */
	struct oa keys;
	struct kone kone;
	/* Document buffer. Compact key offsets are into doc->buf. */
	struct sb *doc;
	/* 1 when pretty keys point at sealed pieces. */
	int key_ext;
	/* Flatten-cycle memo, keyed by the struct pointer.
	 * Low three tag bits are the walk state.
	 * Bit 0x10 stores a name-clash result. Bit 0x20 is a clash.
	 * Bit 0x40 is a flatten join, recorded on the same visit. */
	struct oa flat;
	/* First struct the memo sees. The table waits for a second struct. */
	const struct capn_dyn_struct *flat_one;
	int flat_tag;
	/* 1 while the object being written joins child names. */
	int key_log;
	/* Generation of that object. The key slot stores the full counter. */
	size_t key_gen;
};

static int path_step(struct capn_jstate *js, const void *data, int op);
static int path_enter(struct capn_jstate *js, const void *data);
static void path_clear(struct capn_jstate *js);

/* --- values read from a message ---------------------------------------- */

/* One value as read: scalars as raw bits, pointer kinds as the resolved
 * pointer (CAPN_NULL when unset). */
struct dv {
	uint64_t bits;
	capn_ptr p;
	capn_text text;
	capn_data data;
	/* 1 nesting stop, 2 pointer outside the message, 3 traversal stop.
	 * The value stays on this private field. decode_err stores 0 or 1. */
	int cut;
	/* Non-null pointer word read when cut is a nesting stop. */
	uint64_t edge;
};


/* Size a List(parameter) from the binding in `fr`. The field descriptor
 * still names the parameter; the brand lives on the enclosing struct. */
static void check_after_brand(capn_ptr *p, const struct capn_dyn_type *t,
                              const struct frame *fr)
{
	struct capn_dyn_type tmp;
	const struct frame *efr;
	const struct capn_dyn_type *et;

	if (list_elem_is_param(t)) {
		efr = fr;
		et = resolve(t->elem, &efr);
		tmp = *t;
		tmp.elem = et;
		check_dyn_ptr(p, &tmp);
		return;
	}
	check_dyn_ptr(p, t);
}

static int capn_json_load_word(const capn_ptr *st, unsigned off, uint64_t *w);

/* 1 when a failed follow is a bounds or tag error.
 * The limit is lifted for one read_ptr. traversal_used,
 * traversal_limit, and lookup are put back afterward.
 * lookup is NULL for that read, so a segment the real budget
 * never reached stays unlinked. traversal_used rewinds to the
 * value from before the public read, so the lifted read charges
 * the pad once when the result is compared with the real limit.
 * A null result whose lifted charge is above the real limit is a
 * traversal stop. Any other null is a bounds error.
 * decode_err stays as the reads set it. read_ptr writes it on the
 * error path and leaves it unread on entry.
 * A session is single-thread. A second thread can
 * observe the lifted limit and the NULL lookup and restore them,
 * leaving the limit off.
 * A segment with no session reads once and skips the lift.
 * read_ptr runs once, with a negative hop count. */
static int json_hard(const capn_ptr *p, int off, size_t used_before)
{
	struct capn *c;
	char *at;
	capn_ptr got;
	size_t used = 0;
	size_t limit = 0;
	size_t lifted;
	size_t eff;
	char saved_lookup[sizeof c->lookup];

	c = p->seg->capn;
	at = p->data + p->datasz + (size_t) off * 8u;
	if (c != NULL) {
		used = c->traversal_used;
		limit = c->traversal_limit;
		memcpy(saved_lookup, &c->lookup, sizeof saved_lookup);
		c->traversal_limit = ~(size_t) 0;
		c->traversal_used = used_before;
		c->lookup = NULL;
	}
	got = read_ptr(p->seg, at, -1);
	if (c == NULL)
		return got.type == CAPN_NULL;
	lifted = c->traversal_used;
	c->traversal_used = used;
	c->traversal_limit = limit;
	memcpy(&c->lookup, saved_lookup, sizeof saved_lookup);
	eff = limit ? limit : CAPN_TRAVERSAL_DEFAULT;
	if (got.type != CAPN_NULL)
		return 0;
	if (lifted > eff)
		return 0;
	return 1;
}

static void json_note_cut(struct capn_jstate *js, int cut)
{
	/* Cut 2 is a bounds error and drops the document.
	 * A later traversal cut leaves that decision in place.
	 * A bounds cut replaces a traversal cut. */
	if (js == NULL || cut == 0 || js->stop == 2)
		return;
	if (cut == 2 || cut > js->stop)
		js->stop = cut;
}

/* cut 1 is a nesting stop: rem is 0 and the word is present.
 * cut 2 is a bounds or tag error. A zero word stays cut 0.
 * The public read still runs. */
static void json_classify(const capn_ptr *p, int off, int got_null, int *cut,
                          uint64_t *edge, size_t used_before)
{
	uint64_t w = 0;
	int rem;
	int stop;

	*cut = 0;
	if (edge != NULL)
		*edge = 0;
	if (p->nesting_valid)
		rem = (int) p->nesting;
	else if (p->seg != NULL && p->seg->capn != NULL &&
	         p->seg->capn->nesting_limit > 0)
		rem = p->seg->capn->nesting_limit;
	else
		rem = CAPN_NESTING_DEFAULT;
	stop = rem == 0;
	if (p->type == CAPN_LIST && p->is_composite_list && stop &&
	    off >= 0 && off < p->len) {
		*cut = 1;
		return;
	}
	if (p->type != CAPN_STRUCT || (unsigned) off >= p->ptrs)
		return;
	if (!stop && !got_null)
		return;
	if (!capn_json_load_word(p, (unsigned) off, &w)) {
		*cut = 2;
		return;
	}
	if (w == 0)
		return;
	if (stop) {
		*cut = 1;
		if (edge != NULL)
			*edge = w;
		return;
	}
	/* A lifted read that finds the object failed on the budget.
	 * The field is omitted. A word read_ptr cannot read is cut 2. */
	if (json_hard(p, off, used_before))
		*cut = 2;
	else
		*cut = 3;
}

static capn_ptr json_getp(capn_ptr st, int off, int resolve, int *cut,
                          uint64_t *edge, struct capn_jstate *js)
{
	capn_ptr p;
	int local = 0;
	int *kc = cut != NULL ? cut : &local;

	{
		size_t used_before = 0;

		if (st.seg != NULL && st.seg->capn != NULL)
			used_before = st.seg->capn->traversal_used;
		p = capn_getp(st, off, resolve);
		json_classify(&st, off, p.type == CAPN_NULL, kc, edge, used_before);
	}
	json_note_cut(js, *kc);
	return p;
}

/* mode 0 follows a pointer. mode 1 reads text. mode 2 reads data.
 * cut is 1 on a nesting stop and 2 when the word is outside the message.
 * The follow charges the traversal counter. */
static capn_ptr dyn_ptr_mode(capn_ptr st, const struct capn_dyn_field *f,
                             struct capn_jstate *js, int *cut, uint64_t *edge)
{
	capn_ptr p;
	int local = 0;
	int *kc = cut != NULL ? cut : &local;

	p = json_getp(st, (int) f->offset, 1, kc, edge, js);
	if (p.type == CAPN_NULL && f->default_ptr != NULL && *kc == 0)
		return *f->default_ptr;
	if (f->type.kind != CAPN_DYN_PARAM)
		check_dyn_ptr(&p, &f->type);
	return p;
}

static void json_take(const capn_ptr *pp, int off, int mode,
                      capn_ptr *out, struct dv *v, const char *def, int deflen,
                      int *cut, struct capn_jstate *js)
{
	capn_ptr p = *pp;
	capn_ptr r;
	capn_text d;
	capn_text t;
	capn_data data;
	int local = 0;
	int *kc = cut != NULL ? cut : &local;
	uint64_t edge = 0;

	memset(&r, 0, sizeof r);
	*kc = 0;
	{
		size_t used_before = 0;

		if (p.seg != NULL && p.seg->capn != NULL)
			used_before = p.seg->capn->traversal_used;
		if (mode == 1) {
		/* Text uses the struct's nesting budget.
		 * The read charges traversal. */
		d.str = def != NULL ? def : "";
		d.len = def != NULL ? deflen : 0;
		d.seg = NULL;
		t = capn_get_text(p, off, d);
		json_classify(&p, off, t.seg == NULL, kc, &edge, used_before);
		if (v != NULL)
			v->text = t;
		if (t.seg != NULL) {
			r.type = CAPN_LIST;
			r.seg = t.seg;
			r.data = (char *) t.str;
			r.len = (int) t.len + 1;
			r.datasz = 1;
		}
		if (v != NULL)
			v->p = r;
	} else if (mode == 2) {
		/* Data uses the struct's nesting budget.
		 * The read charges traversal. */
		data = capn_get_data(p, off);
		json_classify(&p, off, data.p.type == CAPN_NULL, kc, &edge, used_before);
		r = data.p;
		if (v != NULL) {
			v->p = r;
			v->data.p = r;
		}
	} else {
		/* The read charges traversal. */
		r = json_getp(p, off, 1, kc, &edge, NULL);
		}
	}
	if (v != NULL) {
		v->cut = *kc;
		v->edge = edge;
	}
	json_note_cut(js, *kc);
	if (out != NULL)
		*out = r;
}

static void capn_dyn_read_field(capn_ptr st, const struct capn_dyn_field *f,
                               const struct capn_dyn_type *rt, const struct frame *fr,
                               struct dv *v, struct capn_jstate *js)
{
	memset(v, 0, sizeof *v);
	switch (rt->kind) {
	case CAPN_DYN_VOID:
		break;
	case CAPN_DYN_TEXT:
		/* A byte list stays, including length zero.
		 * Any other pointer sets decode_err and becomes null.
		 * Text uses the schema default. The printers read that value.
		 * The pointer read is the same charge a base encode makes. */
		json_take(&st, (int) f->offset, 1, NULL, v, f->default_text,
		          f->default_text_len, NULL, js);
		/* The second pointer read is the charge a base encode makes. */
		json_take(&st, (int) f->offset, 1, NULL, NULL, NULL, 0, NULL, js);
		if (f->type.kind == CAPN_DYN_PARAM)
			check_dyn_ptr(&v->p, rt);
		break;
	case CAPN_DYN_DATA:
		json_take(&st, (int) f->offset, 2, NULL, v, f->default_text,
		          f->default_text_len, NULL, js);
		if (f->type.kind == CAPN_DYN_PARAM)
			check_dyn_ptr(&v->p, rt);
		break;
	case CAPN_DYN_STRUCT:
		if (f->is_group)
			v->p = st;
		else {
			v->p = dyn_ptr_mode(st, f, js, &v->cut, &v->edge);
			if (f->type.kind == CAPN_DYN_PARAM)
				check_dyn_ptr(&v->p, rt);
		}
		break;
	default:
		if (is_pointer_kind(rt->kind)) {
			v->p = dyn_ptr_mode(st, f, js, &v->cut, &v->edge);
			if (f->type.kind == CAPN_DYN_PARAM ||
			    list_elem_is_param(&f->type) || list_elem_is_param(rt))
				check_after_brand(&v->p, rt, fr);
		} else
			v->bits = capn_dyn_get_bits(st, f);
		break;
	}
}

static void json_elem_value(capn_ptr list, const struct capn_dyn_type *t, int i,
                           struct dv *v, struct capn_jstate *js)
{
	capn_list8 l8;
	capn_list16 l16;
	capn_list32 l32;
	capn_list64 l64;
	capn_list1 l1;

	memset(v, 0, sizeof *v);
	switch (t->kind) {
	case CAPN_DYN_VOID:
		break;
	case CAPN_DYN_BOOL:
		l1.p = list;
		v->bits = capn_get1(l1, i) ? 1 : 0;
		break;
	case CAPN_DYN_INT8:
	case CAPN_DYN_UINT8:
		l8.p = list;
		v->bits = capn_get8(l8, i);
		break;
	case CAPN_DYN_INT16:
	case CAPN_DYN_UINT16:
	case CAPN_DYN_ENUM:
		l16.p = list;
		v->bits = capn_get16(l16, i);
		break;
	case CAPN_DYN_INT32:
	case CAPN_DYN_UINT32:
	case CAPN_DYN_FLOAT32:
		l32.p = list;
		v->bits = capn_get32(l32, i);
		break;
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT64:
		l64.p = list;
		v->bits = capn_get64(l64, i);
		break;
	case CAPN_DYN_TEXT:
	case CAPN_DYN_DATA:
		/* A byte list stays, including length zero.
		 * Any other pointer sets decode_err and becomes null.
		 * The printers read the data member of that value. */
		json_take(&list, i, t->kind == CAPN_DYN_TEXT ? 1 : 2, NULL, v,
		          NULL, 0, NULL, js);
		break;
	case CAPN_DYN_STRUCT:
		/* A composite element is returned before follow is read.
		 * The same element comes back for follow 0 and follow 1.
		 * Develop passes 0 here. */
		v->p = json_getp(list, i, 0, &v->cut, NULL, js);
		break;
	default:
		v->p = json_getp(list, i, 1, &v->cut, NULL, js);
		break;
	}
}

static void get_field_value(capn_ptr st, const struct capn_dyn_field *f,
                            const struct capn_dyn_type *rt, const struct frame *fr,
                            struct dv *v)
{
	memset(v, 0, sizeof *v);
	switch (rt->kind) {
	case CAPN_DYN_VOID:
		break;
	case CAPN_DYN_TEXT:
		v->text = capn_dyn_get_text(st, f);
		v->p = capn_dyn_get_ptr(st, f);
		if (f->type.kind == CAPN_DYN_PARAM)
			check_dyn_ptr(&v->p, rt);
		break;
	case CAPN_DYN_DATA:
		/* A parameter is checked only after the brand resolves it.
		 * Copy into v->data afterwards: a rejected pointer is null,
		 * and the text and JSON printers read v->data. */
		v->p = capn_dyn_get_ptr(st, f);
		if (f->type.kind == CAPN_DYN_PARAM)
			check_dyn_ptr(&v->p, rt);
		v->data.p = v->p;
		break;
	case CAPN_DYN_STRUCT:
		if (f->is_group)
			v->p = st;
		else {
			v->p = capn_dyn_get_ptr(st, f);
			if (f->type.kind == CAPN_DYN_PARAM)
				check_dyn_ptr(&v->p, rt);
		}
		break;
	default:
		if (is_pointer_kind(rt->kind)) {
			v->p = capn_dyn_get_ptr(st, f);
			if (f->type.kind == CAPN_DYN_PARAM ||
			    list_elem_is_param(&f->type) || list_elem_is_param(rt))
				check_after_brand(&v->p, rt, fr);
		} else
			v->bits = capn_dyn_get_bits(st, f);
		break;
	}
}

static void get_elem_value(capn_ptr list, const struct capn_dyn_type *t, int i, struct dv *v)
{
	capn_list8 l8;
	capn_list16 l16;
	capn_list32 l32;
	capn_list64 l64;
	capn_list1 l1;

	memset(v, 0, sizeof *v);
	switch (t->kind) {
	case CAPN_DYN_VOID:
		break;
	case CAPN_DYN_BOOL:
		l1.p = list;
		v->bits = capn_get1(l1, i) ? 1 : 0;
		break;
	case CAPN_DYN_INT8:
	case CAPN_DYN_UINT8:
		l8.p = list;
		v->bits = capn_get8(l8, i);
		break;
	case CAPN_DYN_INT16:
	case CAPN_DYN_UINT16:
	case CAPN_DYN_ENUM:
		l16.p = list;
		v->bits = capn_get16(l16, i);
		break;
	case CAPN_DYN_INT32:
	case CAPN_DYN_UINT32:
	case CAPN_DYN_FLOAT32:
		l32.p = list;
		v->bits = capn_get32(l32, i);
		break;
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT64:
		l64.p = list;
		v->bits = capn_get64(l64, i);
		break;
	case CAPN_DYN_TEXT: {
		capn_text def = {0, "", NULL};
		v->p = capn_getp(list, i, 1);
		v->text = capn_get_text(list, i, def);
		break;
	}
	case CAPN_DYN_DATA:
		v->p = capn_getp(list, i, 1);
		v->data = capn_get_data(list, i);
		break;
	case CAPN_DYN_STRUCT:
		v->p = capn_getp(list, i, 0);
		break;
	default:
		v->p = capn_getp(list, i, 1);
		break;
	}
}

static int is_signed(int kind)
{
	return kind == CAPN_DYN_INT8 || kind == CAPN_DYN_INT16 ||
	       kind == CAPN_DYN_INT32 || kind == CAPN_DYN_INT64;
}

static int64_t sign_extend(int kind, uint64_t bits)
{
	switch (kind) {
	case CAPN_DYN_INT8: return (int8_t) bits;
	case CAPN_DYN_INT16: return (int16_t) bits;
	case CAPN_DYN_INT32: return (int32_t) bits;
	default: return (int64_t) bits;
	}
}

static void sb_int(struct sb *b, int kind, uint64_t bits)
{
	char tmp[32];
	if (is_signed(kind))
		snprintf(tmp, sizeof tmp, "%lld", (long long) sign_extend(kind, bits));
	else
		snprintf(tmp, sizeof tmp, "%llu", (unsigned long long) bits);
	sb_str(b, tmp);
}

/* --- text format ------------------------------------------------------- */

/* kj::encodeCEscape: Text keeps bytes >= 0x80 (UTF-8), Data escapes them. */
static void text_escape(struct sb *b, const char *p, int len, int binary)
{
	int i;
	sb_str(b, "\"");
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) p[i];
		switch (c) {
		case '\a': sb_str(b, "\\a"); break;
		case '\b': sb_str(b, "\\b"); break;
		case '\f': sb_str(b, "\\f"); break;
		case '\n': sb_str(b, "\\n"); break;
		case '\r': sb_str(b, "\\r"); break;
		case '\t': sb_str(b, "\\t"); break;
		case '\v': sb_str(b, "\\v"); break;
		case '\'': sb_str(b, "\\'"); break;
		case '"': sb_str(b, "\\\""); break;
		case '\\': sb_str(b, "\\\\"); break;
		default:
			if (c < 0x20 || c == 0x7f || (binary && c >= 0x80))
				sb_fmt(b, "\\%03o", c);
			else
				sb_add(b, (const char *) &c, 1);
		}
	}
	sb_str(b, "\"");
}

static int list_elem_is_param(const struct capn_dyn_type *t);


static void text_struct(struct sb *b, const struct capn_dyn_struct *s, capn_ptr st,
                        const struct frame *fr);

/* The magnitude of n. INT_MIN has none and counts 0, so no name
 * matches, and the reader reports the descriptor as malformed. */
static int enum_count(const struct capn_dyn_enum *en)
{
	unsigned m = en->n < 0 ? 0u - (unsigned) en->n : (unsigned) en->n;
	return (int) (m & (unsigned) INT_MAX);
}

static int enum_bad(const struct capn_dyn_enum *en)
{
	return en != NULL && en->n == INT_MIN;
}

static int enum_dup(const struct capn_dyn_enum *en)
{
	return en->n < 0;
}

/* Repeated annotated names. A negative count with unique stored
 * names reports no collision. The caller reports INT_MIN. */
static int capn_json_names_collide(const struct capn_dyn_enum *en, int n)
{
	int i, k;

	for (i = 1; i < n; i++) {
		const char *a = capn_json_enum_name(en, i);

		if (a == NULL)
			continue;
		for (k = 0; k < i; k++) {
			const char *b = capn_json_enum_name(en, k);

			if (b != NULL && strcmp(a, b) == 0)
				return 1;
		}
	}
	return 0;
}

static int capn_json_enum_collide(const struct capn_dyn_enum *en)
{
	if (en == NULL)
		return 0;
	if (enum_bad(en))
		return 1;
	/* A negative count with no JSON name list is the generator's
	 * mark for repeated names that were not stored. */
	if (en->n < 0 && en->json_names == NULL)
		return 1;
	return capn_json_names_collide(en, enum_count(en));
}

static void text_enum(struct sb *b, const struct capn_dyn_enum *e, uint64_t v)
{
	if (e != NULL && v < (uint64_t) enum_count(e) && e->names[v] != NULL) {
		sb_str(b, e->names[v]);
	} else if (enum_bad(e)) {
		b->err = 1;
	} else {
		sb_str(b, "(");
		sb_int(b, CAPN_DYN_UINT16, v);
		sb_str(b, ")");
	}
}

static void text_value(struct sb *b, const struct capn_dyn_type *t,
                       const struct frame *fr, struct dv *v);

static void text_list(struct sb *b, const struct capn_dyn_type *t,
                      const struct frame *fr, capn_ptr list)
{
	int i, n;
	struct dv ev;
	const struct frame *efr = fr;
	const struct capn_dyn_type *et = resolve(t->elem, &efr);

	capn_resolve(&list);
	n = capn_ptr_len(list);
	sb_str(b, "[");
	for (i = 0; i < n; i++) {
		if (i)
			sb_str(b, ", ");
		get_elem_value(list, et, i, &ev);
		text_value(b, et, efr, &ev);
	}
	sb_str(b, "]");
}

static void text_value(struct sb *b, const struct capn_dyn_type *t,
                       const struct frame *fr, struct dv *v)
{
	switch (t->kind) {
	case CAPN_DYN_VOID:
		sb_str(b, "void");
		break;
	case CAPN_DYN_BOOL:
		sb_str(b, v->bits ? "true" : "false");
		break;
	case CAPN_DYN_INT8: case CAPN_DYN_INT16: case CAPN_DYN_INT32: case CAPN_DYN_INT64:
	case CAPN_DYN_UINT8: case CAPN_DYN_UINT16: case CAPN_DYN_UINT32: case CAPN_DYN_UINT64:
		sb_int(b, t->kind, v->bits);
		break;
	case CAPN_DYN_FLOAT32:
		sb_float(b, capn_to_f32((uint32_t) v->bits));
		break;
	case CAPN_DYN_FLOAT64:
		sb_double(b, capn_to_f64(v->bits));
		break;
	case CAPN_DYN_ENUM:
		text_enum(b, t->en, v->bits);
		break;
	case CAPN_DYN_TEXT:
		text_escape(b, v->text.str ? v->text.str : "", v->text.len, 0);
		break;
	case CAPN_DYN_DATA: {
		capn_list8 l;
		int i, n = capn_len(v->data);
		char *tmp = (char *) malloc(n > 0 ? (size_t) n : 1);
		if (tmp == NULL) {
			b->err = 1;
			break;
		}
		l.p = v->data.p;
		for (i = 0; i < n; i++)
			tmp[i] = (char) capn_get8(l, i);
		text_escape(b, tmp, n, 1);
		free(tmp);
		break;
	}
	case CAPN_DYN_LIST:
		text_list(b, t, fr, v->p);
		break;
	case CAPN_DYN_STRUCT:
		if (t->st != NULL) {
			struct frame nf;
			enter_struct(&nf, t, fr);
			text_struct(b, t->st, v->p, &nf);
		} else {
			sb_str(b, "<opaque pointer>");
		}
		break;
	case CAPN_DYN_INTERFACE:
		sb_str(b, "<external capability>");
		break;
	default:
		sb_str(b, "<opaque pointer>");
		break;
	}
}

/* Whether a field has a value, reading generic parameters through `fr`. */
static int field_has(const struct capn_dyn_struct *s, capn_ptr st,
                     const struct capn_dyn_field *f, const struct capn_dyn_type *rt)
{
	if (!capn_dyn_is_active(s, st, f))
		return 0;
	if (rt->kind == CAPN_DYN_STRUCT && f->is_group)
		return 1;
	if (is_pointer_kind(rt->kind))
		return wire_ptr(st, f).type != CAPN_NULL;
	return 1;
}

/* `capnp decode` prints the active union member even when its pointer
 * is unset, unless it is the union's first member. */
static int text_shown(const struct capn_dyn_struct *s, capn_ptr st,
                      const struct capn_dyn_field *f, const struct capn_dyn_type *rt)
{
	if (field_has(s, st, f, rt))
		return 1;
	return f->discriminant != CAPN_DYN_NO_DISCRIMINANT && f->discriminant != 0 &&
	       capn_dyn_is_active(s, st, f);
}

static void text_struct(struct sb *b, const struct capn_dyn_struct *s, capn_ptr st,
                        const struct frame *fr)
{
	int i, first = 1;
	struct dv v;

	capn_resolve(&st);
	sb_str(b, "(");
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		const struct frame *ffr = fr;
		const struct capn_dyn_type *rt = resolve(&f->type, &ffr);
		if (!text_shown(s, st, f, rt))
			continue;
		if (!first)
			sb_str(b, ", ");
		first = 0;
		sb_str(b, f->name);
		sb_str(b, " = ");
		get_field_value(st, f, rt, ffr, &v);
		/* A group is read in the struct's own frame, not a new one. */
		if (f->is_group)
			text_struct(b, rt->st, v.p, fr);
		else
			text_value(b, rt, ffr, &v);
	}
	sb_str(b, ")");
}

char *capn_dyn_to_text(const struct capn_dyn_struct *s, capn_ptr st)
{
	struct sb b;
	memset(&b, 0, sizeof b);
	text_struct(&b, s, st, NULL);
	if (b.err) {
		free(b.buf);
		return NULL;
	}
	return b.buf ? b.buf : empty_string();
}

/* Multi-line text, as `capnp decode` prints it. Indent amount starts at
 * 1. A list or struct stays on one line when every item is at most 24
 * bytes, contains no newline, and a struct's items total at most 64. */

enum { PRETTY_BARE = 0, PRETTY_PREFIXED = 1, PRETTY_LIST = 0, PRETTY_RECORD = 1 };

struct piece {
	char *s;
	size_t n;
};

static struct piece piece_fail(void)
{
	struct piece p;
	p.s = NULL;
	p.n = 0;
	return p;
}

static struct piece piece_from_sb(struct sb *b)
{
	struct piece p;
	if (b->err) {
		free(b->buf);
		return piece_fail();
	}
	if (b->buf == NULL)
		b->buf = empty_string();
	if (b->buf == NULL)
		return piece_fail();
	p.s = b->buf;
	p.n = b->len;
	return p;
}

static int piece_inline(const struct piece *p)
{
	size_t i;
	if (p->s == NULL || p->n > 24)
		return 0;
	for (i = 0; i < p->n; i++)
		if (p->s[i] == '\n')
			return 0;
	return 1;
}

static struct piece pretty_value(const struct capn_dyn_type *t, const struct frame *fr,
                                 struct dv *v, int amount, int mode);

static struct piece pretty_delimit(struct piece *items, int n, int amount, int mode, int kind)
{
	struct sb b;
	int i, all = 1;
	size_t total = 0;
	char pad[80];
	int padn;

	memset(&b, 0, sizeof b);
	if (amount != 0) {
		for (i = 0; i < n; i++) {
			if (!piece_inline(&items[i])) {
				all = 0;
				break;
			}
			if (kind == PRETTY_RECORD) {
				total += items[i].n;
				if (total > 64) {
					all = 0;
					break;
				}
			}
		}
	}
	if (amount == 0 || all) {
		for (i = 0; i < n; i++) {
			if (i)
				sb_str(&b, ", ");
			sb_add(&b, items[i].s, items[i].n);
		}
	} else {
		padn = amount * 2;
		if (padn > (int) sizeof pad - 1)
			padn = (int) sizeof pad - 1;
		memset(pad, ' ', (size_t) padn);
		pad[padn] = '\0';
		if (mode == PRETTY_BARE)
			sb_str(&b, " ");
		else {
			sb_str(&b, "\n");
			sb_str(&b, pad);
		}
		for (i = 0; i < n; i++) {
			if (i) {
				sb_str(&b, ",\n");
				sb_str(&b, pad);
			}
			sb_add(&b, items[i].s, items[i].n);
		}
		sb_str(&b, " ");
	}
	return piece_from_sb(&b);
}

static struct piece pretty_list(const struct capn_dyn_type *t, const struct frame *fr,
                                capn_ptr list, int amount, int mode)
{
	const struct frame *efr = fr;
	const struct capn_dyn_type *et = resolve(t->elem, &efr);
	struct piece *items = NULL;
	struct piece body;
	struct sb b;
	int i, n;

	capn_resolve(&list);
	n = capn_ptr_len(list);
	if (n < 0)
		n = 0;
	if (n > 0) {
		items = (struct piece *) calloc((size_t) n, sizeof *items);
		if (items == NULL)
			return piece_fail();
	}
	for (i = 0; i < n; i++) {
		struct dv ev;
		get_elem_value(list, et, i, &ev);
		items[i] = pretty_value(et, efr, &ev, amount + 1, PRETTY_BARE);
		if (items[i].s == NULL)
			goto fail;
	}
	body = pretty_delimit(items, n, amount, mode, PRETTY_LIST);
	for (i = 0; i < n; i++)
		free(items[i].s);
	free(items);
	if (body.s == NULL)
		return piece_fail();
	memset(&b, 0, sizeof b);
	sb_str(&b, "[");
	sb_add(&b, body.s, body.n);
	sb_str(&b, "]");
	free(body.s);
	return piece_from_sb(&b);
fail:
	for (i = 0; i < n; i++)
		free(items[i].s);
	free(items);
	return piece_fail();
}

static struct piece pretty_struct(const struct capn_dyn_struct *s, capn_ptr st,
                                  const struct frame *fr, int amount, int mode)
{
	struct piece *items = NULL;
	struct piece body;
	struct sb b;
	int i, n = 0, slot = 0;
	capn_resolve(&st);
	if (s->nfields > 0) {
		items = (struct piece *) calloc((size_t) s->nfields, sizeof *items);
		if (items == NULL)
			return piece_fail();
	}
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		const struct frame *ffr = fr;
		const struct capn_dyn_type *rt = resolve(&f->type, &ffr);
		struct dv v;
		struct piece val;
		struct sb item;

		if (!text_shown(s, st, f, rt))
			continue;
		get_field_value(st, f, rt, ffr, &v);
		if (f->is_group)
			val = pretty_struct(rt->st, v.p, fr, amount + 1, PRETTY_PREFIXED);
		else
			val = pretty_value(rt, ffr, &v, amount + 1, PRETTY_PREFIXED);
		if (val.s == NULL)
			goto fail;
		memset(&item, 0, sizeof item);
		sb_str(&item, f->name);
		sb_str(&item, " = ");
		sb_add(&item, val.s, val.n);
		free(val.s);
		items[slot] = piece_from_sb(&item);
		if (items[slot].s == NULL)
			goto fail;
		slot++;
		n++;
	}
	body = pretty_delimit(items, n, amount, mode, PRETTY_RECORD);
	for (i = 0; i < n; i++)
		free(items[i].s);
	free(items);
	items = NULL;
	if (body.s == NULL)
		return piece_fail();
	memset(&b, 0, sizeof b);
	sb_str(&b, "(");
	sb_add(&b, body.s, body.n);
	sb_str(&b, ")");
	free(body.s);
	return piece_from_sb(&b);
fail:
	for (i = 0; i < n; i++)
		free(items[i].s);
	free(items);
	return piece_fail();
}

static struct piece pretty_value(const struct capn_dyn_type *t, const struct frame *fr,
                                 struct dv *v, int amount, int mode)
{
	struct sb b;

	switch (t->kind) {
	case CAPN_DYN_LIST:
		return pretty_list(t, fr, v->p, amount, mode);
	case CAPN_DYN_STRUCT:
		if (t->st != NULL) {
			struct frame nf;
			enter_struct(&nf, t, fr);
			return pretty_struct(t->st, v->p, &nf, amount, mode);
		}
		break;
	default:
		break;
	}
	memset(&b, 0, sizeof b);
	text_value(&b, t, fr, v);
	return piece_from_sb(&b);
}

char *capn_dyn_to_text_pretty(const struct capn_dyn_struct *s, capn_ptr st)
{
	struct piece p = pretty_struct(s, st, NULL, 1, PRETTY_BARE);
	return p.s;
}

/* --- JSON output ------------------------------------------------------- */
struct jctx {
	struct sb *b;
	struct capn_jstate *js;
	const char *colon;
	const char *comma;
};

/* One saved count frame. The count walk stores this beside the caller. */
struct capn_json_count {
	char *data;
	const void *fr;
	const struct capn_json_count *up;
};

/* One type whose default image is being written. The field walk keeps this in its frame. */
struct capn_json_zero {
	const void *type;
	const struct capn_json_zero *up;
};


static void sb_add_run(struct sb *b, const char *s, size_t n)
{
	sb_add(b, s, n);
}

static void json_escape_slow(struct sb *b, const char *p, int len)
{
	int i;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) p[i];
		switch (c) {
		case '"': sb_str(b, "\\\""); break;
		case '\\': sb_str(b, "\\\\"); break;
		case '\b': sb_str(b, "\\b"); break;
		case '\f': sb_str(b, "\\f"); break;
		case '\n': sb_str(b, "\\n"); break;
		case '\r': sb_str(b, "\\r"); break;
		case '\t': sb_str(b, "\\t"); break;
		default:
			if (c < 0x20)
				sb_fmt(b, "\\u%04x", c);
			else
				sb_add_run(b, (const char *) &c, 1);
		}
	}
}

/* Index of the first byte that needs a JSON escape, or len. */
static int json_plain_span(const char *p, int len)
{
	int i;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) p[i];

		if (c < 0x20)
			return i;
		if (c == '"')
			return i;
		if (c == '\\')
			return i;
	}
	return len;
}

/* Ordinary text is one append. A byte that needs an escape takes the
 * slow walk from that byte, after the plain prefix is already written. */
static void json_escape_chars(struct sb *b, const char *p, int len)
{
	int n = json_plain_span(p, len);

	if (n > 0)
		sb_add_run(b, p, (size_t) n);
	if (n < len)
		json_escape_slow(b, p + n, len - n);
}

static void json_escape(struct sb *b, const char *p, int len)
{
	sb_str(b, "\"");
	json_escape_chars(b, p, len);
	sb_str(b, "\"");
}

static void json_value(struct jctx *j, const struct capn_dyn_type *t,
                       const struct frame *fr, struct dv *v,
                       const struct capn_json_path *path,
                       const struct capn_json_zero *zeros);
static struct piece json_pretty_list(struct capn_jstate *js, const struct capn_dyn_type *t,
                                     const struct frame *fr, capn_ptr list, int indent,
                                     int *multiline, int has_prefix,
                                     const struct capn_json_path *path,
                                     const struct capn_json_zero *zeros);
static struct piece json_pretty_struct(const struct capn_dyn_struct *s, capn_ptr st,
                                       const struct frame *fr, int indent, int *multiline,
                                       int has_prefix, const struct capn_json_path *path,
                                       const struct capn_json_zero *zeros,
                                       struct capn_jstate *js);

static int jtype_dup(const struct capn_dyn_type *t)
{
	if (t->kind == CAPN_DYN_STRUCT && t->st != NULL && t->st->json_dup)
		return 1;
	if (t->kind == CAPN_DYN_ENUM && t->en != NULL && enum_dup(t->en))
		return 1;
	return 0;
}

/* 1 when a parameter field resolves to an enum with a negative name count. */
static int jparam_dup(const struct capn_dyn_field *f, const struct capn_dyn_type *rt)
{
	return f->type.kind == CAPN_DYN_PARAM && rt->kind == CAPN_DYN_ENUM &&
	    rt->en != NULL && enum_dup(rt->en);
}

static void json_value_body(struct jctx *j, const struct capn_dyn_type *t,
                            const struct frame *fr, struct dv *v,
                            const struct capn_json_path *path,
                            const struct capn_json_zero *zeros)
{
	struct sb *b = j->b;

	switch (t->kind) {
	case CAPN_DYN_VOID:
		sb_str(b, "null");
		break;
	case CAPN_DYN_BOOL:
		sb_str(b, v->bits ? "true" : "false");
		break;
	case CAPN_DYN_INT8: case CAPN_DYN_INT16: case CAPN_DYN_INT32:
	case CAPN_DYN_UINT8: case CAPN_DYN_UINT16: case CAPN_DYN_UINT32:
		sb_int(b, t->kind, v->bits);
		break;
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
		sb_str(b, "\"");
		sb_int(b, t->kind, v->bits);
		sb_str(b, "\"");
		break;
	case CAPN_DYN_FLOAT32:
		json_float(b, (double) capn_to_f32((uint32_t) v->bits));
		break;
	case CAPN_DYN_FLOAT64:
		json_float(b, capn_to_f64(v->bits));
		break;
	case CAPN_DYN_ENUM: {
		const char *en = NULL;
		if (capn_json_enum_pick(t->en, v->bits, capn_json_plain(j->js), &en)) {
			b->err = 1;
			break;
		}
		if (en != NULL)
			json_escape(b, en, (int) strlen(en));
		else
			sb_int(b, CAPN_DYN_UINT16, v->bits);
		break;
	}
	case CAPN_DYN_TEXT:
		json_escape(b, v->text.str ? v->text.str : "", v->text.len);
		break;
	case CAPN_DYN_DATA: {
		capn_list8 l;
		int i, n = capn_len(v->data);
		l.p = v->data.p;
		sb_str(b, "[");
		for (i = 0; i < n; i++) {
			if (i)
				sb_str(b, j->comma);
			sb_fmt(b, "%u", (unsigned) capn_get8(l, i));
		}
		sb_str(b, "]");
		break;
	}
	case CAPN_DYN_LIST: {
		capn_ptr list = v->p;
		int i, n;
		struct dv ev;
		const struct frame *efr = fr;
		const struct capn_dyn_type *et = resolve(t->elem, &efr);

		capn_resolve(&list);
		n = capn_ptr_len(list);
		j->b->err |= !capn_json_plain(j->js) && n > 0 && capn_json_ann_bad(et);
		sb_str(b, "[");
		if (!j->b->err) {
			char slot;
			struct capn_json_path node;
			const struct capn_json_path *down = path;

			if (j->js != NULL) {
				node.data = &slot;
				node.up = path;
				down = &node;
			}
			for (i = 0; i < n; i++) {
				json_elem_value(list, et, i, &ev, j->js);
				/* A nesting stop leaves the element unread.
				 * The zero image stays out of the list.
				 * decode_err is 1 and the prefix stays. */
				if (ev.cut == 1 && et->kind == CAPN_DYN_STRUCT) {
					if (list.seg != NULL && list.seg->capn != NULL)
						list.seg->capn->decode_err = 1;
					break;
				}
				if (i)
					sb_str(b, j->comma);
				json_value(j, et, efr, &ev, down, zeros);
				if (j->b->err || (j->js != NULL && j->js->bad))
					break;
			}
		}
		sb_str(b, "]");
		break;
	}
	default:
		sb_str(b, "null");
		break;
	}
}

static void json_value(struct jctx *j, const struct capn_dyn_type *t,
                       const struct frame *fr, struct dv *v,
                       const struct capn_json_path *path,
                       const struct capn_json_zero *zeros)
{
	if (t->kind == CAPN_DYN_STRUCT) {
		struct frame nf;

		if (t->st == NULL) {
			sb_str(j->b, "null");
			return;
		}
		enter_struct(&nf, t, fr);
		capn_json_struct(j, t->st, &v->p, &nf, path, zeros);
		return;
	}
	json_value_body(j, t, fr, v, path, zeros);
}

static const char *json_key(const struct capn_dyn_field *f)
{
	return f->json_name != NULL ? f->json_name : f->name;
}

static int json_is_key(const struct capn_dyn_struct *s, const struct capn_dyn_field *f)
{
	return !f->json_flatten &&
	    (f->discriminant == CAPN_DYN_NO_DISCRIMINANT || s->json_disc_value == NULL);
}
static void pre_escape(struct sb *b, const struct capn_json_pre *p)
{
	if (p == NULL)
		return;
	pre_escape(b, p->up);
	if (p->s != NULL && p->s[0] != 0)
		json_escape_chars(b, p->s, (int) strlen(p->s));
}

static void json_escape_prefixed(struct sb *b, const struct capn_json_pre *prefix,
                                 const char *name)
{
	size_t nn;
	size_t mark;

	if (name == NULL)
		name = "";
	nn = strlen(name);
	mark = b->len;
	if (prefix == NULL)
		json_escape(b, name, (int) nn);
	else {
		sb_str(b, "\"");
		pre_escape(b, prefix);
		json_escape_chars(b, name, (int) nn);
		sb_str(b, "\"");
	}
	/* Compact writes the key into the document buffer. The table stores
	 * the offset of that span. Pretty seals the key into a field piece
	 * and records it after the piece is finished. */
	/* key_log is clear when this object records no keys. The note
	 * returns immediately in that case, so the call stays off. */
	if (b->err == 0 && b->own != NULL && b->own->key_log && b->own->doc == b &&
	    key_note(b->own, NULL, mark, b->own->dup_ok > 0) != 0)
		b->err = 1;
}

static void json_bytes(struct jctx *j, const uint8_t *p, int n, int enc)
{
	static const char b64[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	static const char hexd[] = "0123456789abcdef";
	int i;

	sb_str(j->b, "\"");
	if (enc == 1) {
		for (i = 0; i < n; i += 3) {
			unsigned v = (unsigned) p[i] << 16;
			int left = n - i;
			if (left > 1)
				v |= (unsigned) p[i + 1] << 8;
			if (left > 2)
				v |= (unsigned) p[i + 2];
			sb_fmt(j->b, "%c", b64[(v >> 18) & 63]);
			sb_fmt(j->b, "%c", b64[(v >> 12) & 63]);
			sb_fmt(j->b, "%c", left > 1 ? b64[(v >> 6) & 63] : '=');
			sb_fmt(j->b, "%c", left > 2 ? b64[v & 63] : '=');
		}
	} else {
		for (i = 0; i < n; i++) {
			sb_fmt(j->b, "%c", hexd[p[i] >> 4]);
			sb_fmt(j->b, "%c", hexd[p[i] & 15]);
		}
	}
	sb_str(j->b, "\"");
}

static void json_data_value(struct jctx *j, struct dv *v, int enc)
{
	capn_list8 l;
	int n, i;
	uint8_t *tmp;

	if (enc == 0) {
		struct capn_dyn_type dt;

		/* C++14 rejects the address of a compound literal.
		 * capn-test.cpp compiles this file as C++. The local
		 * struct is the data type develop builds inline. */
		memset(&dt, 0, sizeof dt);
		dt.kind = CAPN_DYN_DATA;
		json_value(j, &dt, NULL, v, NULL, NULL);
		return;
	}
	l.p = v->data.p;
	n = capn_len(v->data);
	if (n < 0)
		n = 0;
	tmp = n > 0 ? (uint8_t *) malloc((size_t) n) : NULL;
	if (n > 0 && tmp == NULL) {
		j->b->err = 1;
		if (j->js != NULL)
			j->js->oom = 1;
		return;
	}
	for (i = 0; i < n; i++)
		tmp[i] = capn_get8(l, i);
	json_bytes(j, tmp, n, enc);
	free(tmp);
}

static const struct capn_dyn_field *active_union_field(const struct capn_dyn_struct *s, capn_ptr st)
{
	int which = capn_dyn_which(s, st);
	int i;
	if (which < 0)
		return NULL;
	for (i = 0; i < s->nfields; i++) {
		if (s->fields[i].discriminant == (uint32_t) which)
			return &s->fields[i];
	}
	return NULL;
}

static int json_fields_at(struct jctx *j, const struct capn_dyn_struct *s,
                          capn_ptr *st, const struct frame *fr,
                          const struct capn_json_pre *prefix, int first,
                          const struct capn_json_path *path,
                          const struct capn_json_zero *zeros, int local,
                          const struct capn_dyn_struct *group_parent);

/* kind 0 is finished in json_emit_field.
 * kind 1 writes a nested value.
 * kind 2 writes a flattened group.
 * kind 3 writes a flattened struct.
 * The caller writes the nested document after json_emit_field returns,
 * so the field frame is gone before the next struct.
 * prefix_seg is the piece this edge adds. The caller builds the node
 * on its own frame, which is the frame that owns the child call. */
struct emit_job {
	int kind;
	int first;
	struct capn_jstate *js;
	const struct capn_dyn_type *rt;
	const struct frame *ffr;
	struct dv v;
	capn_ptr st;
	const struct capn_json_pre *prefix_up;
	const char *prefix_seg;
};

static int emit_null_key(struct jctx *j, const struct capn_json_pre *prefix,
                         const char *key, int first)
{
	if (!first)
		sb_str(j->b, j->comma);
	json_escape_prefixed(j->b, prefix, key);
	sb_str(j->b, j->colon);
	sb_str(j->b, "null");
	return 0;
}

static int plain_zero_arm(struct capn_jstate *js, int active,
                          const struct capn_dyn_field *f,
                          const struct capn_dyn_type *rt, capn_ptr st)
{
	if (!capn_json_plain(js) || !active || !is_pointer_kind(rt->kind))
		return 0;
	if (f->is_group)
		return 0;
	if (f->discriminant != 0)
		return 0;
	return capn_json_word_zero(&st, f->offset, js);
}

/* A null pointer in the default arm is omitted when that arm's own
 * default member is a pointer. A data member expands to its default. */
static int null_union_arm(int active, const struct capn_dyn_field *f,
                          const struct capn_dyn_type *rt, const capn_ptr *st)
{
	const struct capn_dyn_field *arm = NULL;
	int i, kind;

	if (!active || f->is_group || f->discriminant != 0)
		return 0;
	if (rt->kind != CAPN_DYN_STRUCT || rt->st == NULL || rt->st->union_count == 0)
		return 0;
	for (i = 0; i < rt->st->nfields; i++) {
		if (rt->st->fields[i].discriminant == 0) {
			arm = &rt->st->fields[i];
			break;
		}
	}
	if (arm == NULL)
		return 0;
	kind = arm->type.kind;
	if (kind != CAPN_DYN_STRUCT && kind != CAPN_DYN_LIST &&
	    kind != CAPN_DYN_TEXT && kind != CAPN_DYN_DATA &&
	    kind != CAPN_DYN_ANYPOINTER && kind != CAPN_DYN_INTERFACE &&
	    kind != CAPN_DYN_PARAM)
		return 0;
	return capn_json_word_zero(st, f->offset, NULL);
}

enum {
	JF_SKIP = 0,
	JF_NULLKEY = 1,
	JF_CUT_ARM = 2,
	JF_FLAT_GROUP = 3,
	JF_FLAT_PTR = 4,
	JF_CYCLE = 5,
	JF_ZERO = 6,
	JF_VALUE = 7
};

struct jopen {
	const struct frame *ffr;
	const struct capn_dyn_type *rt;
	struct dv v;
	const char *kname;
	const char *prefix_seg;
	capn_ptr st;
};

/* The decision shared by the compact writer, the pretty writer, and the count.
 * Neither writer is called from here. The caller emits the text.
 * count_pass leaves a back edge to the count chain. The chain records it.
 * A non-union scalar is answered by json_open_field. This walk is the
 * pointer decision, so it stays out of that short path. */
static int json_open_slow(struct capn_jstate *js, const struct capn_dyn_struct *s,
                          capn_ptr st, const struct capn_dyn_field *f,
                          const struct frame *fr, const char *key_over, int active,
                          const struct capn_json_zero *zeros, int count_pass,
                          struct jopen *o)
{
	int present;
	int stop0 = js != NULL ? js->stop : 0;

	o->ffr = fr;
	o->rt = resolve(&f->type, &o->ffr);
	o->st = st;
	o->kname = NULL;
	o->prefix_seg = NULL;
	present = 1;
	if (o->rt->kind == CAPN_DYN_INTERFACE || o->rt->kind == CAPN_DYN_ANYPOINTER)
		return JF_SKIP;
	if (o->rt->kind == CAPN_DYN_STRUCT && !f->is_group && o->rt->st == NULL)
		return JF_SKIP;
	if ((o->rt->kind != CAPN_DYN_STRUCT &&
	     plain_zero_arm(js, active, f, o->rt, o->st)) ||
	    (o->rt->st == s && null_union_arm(active, f, o->rt, &o->st)))
		return JF_SKIP;
	if (!active && !json_field_has(s, &o->st, f, o->rt->kind, js))
		return JF_SKIP;
	if (capn_json_plain(js) && active && is_pointer_kind(o->rt->kind))
		present = !capn_json_word_zero(&o->st, (unsigned) f->offset, js);
	o->kname = key_over != NULL ? key_over :
	           (capn_json_plain(js) || f->json_name == NULL ? f->name : f->json_name);
	if (capn_json_plain(js) && active && !present && is_pointer_kind(o->rt->kind)) {
		if (f->discriminant == 0 && o->rt->kind != CAPN_DYN_STRUCT)
			return JF_SKIP;
		if (f->discriminant != 0 &&
		    (o->rt->kind == CAPN_DYN_TEXT || o->rt->kind == CAPN_DYN_STRUCT ||
		     o->rt->kind == CAPN_DYN_LIST || o->rt->kind == CAPN_DYN_DATA ||
		     o->rt->kind == CAPN_DYN_ANYPOINTER))
			return JF_NULLKEY;
	}
	capn_dyn_read_field(o->st, f, o->rt, o->ffr, &o->v, js);
	/* An unreadable list whose element type is null is omitted.
	 * The document stays. A typed unreadable word still stops. */
	if (o->rt->kind == CAPN_DYN_LIST && o->rt->elem == NULL &&
	    o->v.p.type == CAPN_NULL) {
		if (js != NULL && js->stop == 2 && stop0 < 2)
			js->stop = stop0;
		return JF_SKIP;
	}
	/* The budget stopped the follow. Omit the field. */
	if (js != NULL && o->v.cut == 3 && !f->is_group &&
	    (o->rt->kind == CAPN_DYN_STRUCT || o->rt->kind == CAPN_DYN_LIST) &&
	    o->v.p.type == CAPN_NULL)
		return JF_SKIP;
	if (js != NULL && o->v.cut == 1 && !f->is_group &&
	    (o->rt->kind == CAPN_DYN_STRUCT || o->rt->kind == CAPN_DYN_LIST) &&
	    o->v.p.type == CAPN_NULL && o->v.edge != 0) {
		if (active && f->discriminant != CAPN_DYN_NO_DISCRIMINANT)
			return JF_CUT_ARM;
		return JF_SKIP;
	}
	if (!capn_json_plain(js) && capn_json_flatten_ok(f, o->rt)) {
		if (f->json_prefix != NULL && f->json_prefix[0] != 0)
			o->prefix_seg = f->json_prefix;
		return f->is_group ? JF_FLAT_GROUP : JF_FLAT_PTR;
	}
	if (!count_pass && !f->is_group && o->rt->kind == CAPN_DYN_STRUCT &&
	    o->rt->st != NULL) {
		if (capn_json_cycle(js, &o->st, &o->v.p, 0, o->rt->st->pointers) == 1)
			return JF_CYCLE;
	}
	if (!f->is_group && o->rt->kind == CAPN_DYN_STRUCT && o->rt->st != NULL &&
	    (o->v.p.type == CAPN_NULL || o->v.p.data == NULL)) {
		if (capn_json_plain(js) && f->discriminant == 0 && o->rt->st != s &&
		    capn_json_word_zero(&o->st, (unsigned) f->offset, js))
			return JF_SKIP;
		if (o->st.seg == NULL && capn_json_zero_seen(js, zeros, o->rt->st))
			return JF_NULLKEY;
		return JF_ZERO;
	}
	return JF_VALUE;
}

static int json_open_field(struct capn_jstate *js, const struct capn_dyn_struct *s,
                           capn_ptr st, const struct capn_dyn_field *f,
                           const struct frame *fr, const char *key_over, int active,
                           const struct capn_json_zero *zeros, int count_pass,
                           struct jopen *o)
{
	/* A non-union scalar is present. The pointer checks do not apply. */
	if (f->type.kind <= CAPN_DYN_FLOAT64 && !f->is_group &&
	    f->discriminant == CAPN_DYN_NO_DISCRIMINANT) {
		o->ffr = fr;
		o->rt = &f->type;
		o->st = st;
		o->prefix_seg = NULL;
		o->kname = key_over != NULL ? key_over :
		           (capn_json_plain(js) || f->json_name == NULL ? f->name : f->json_name);
		memset(&o->v, 0, sizeof o->v);
		o->v.bits = capn_dyn_get_bits(st, f);
		return JF_VALUE;
	}
	return json_open_slow(js, s, st, f, fr, key_over, active, zeros, count_pass, o);
}

/* `active` writes the field even when its pointer is unset, as the JSON
 * handler of `capnp convert` does for the active union member. */
static int
json_emit_field(struct jctx *j, const struct capn_dyn_struct *s, capn_ptr st,
                           const struct capn_dyn_field *f, const struct frame *fr,
                           const struct capn_json_pre *prefix, const char *key,
                           int first, int active,
                           struct emit_job *job,
                           const struct capn_json_zero *zeros)
{
	struct jopen o;
	struct capn_jstate *js = j->js;
	int code;

	job->kind = 0;
	job->prefix_seg = NULL;
	job->prefix_up = NULL;
	job->js = js;
	code = json_open_field(js, s, st, f, fr, key, active, zeros, 0, &o);
	if (code == JF_SKIP)
		return first;
	if (code == JF_NULLKEY)
		return emit_null_key(j, prefix, o.kname, first);
	if (code == JF_CUT_ARM) {
		if (js != NULL)
			js->bad = 1;
		j->b->err = 1;
		return first;
	}
	if (code == JF_FLAT_GROUP || code == JF_FLAT_PTR) {
		job->rt = o.rt;
		job->v = o.v;
		job->st = o.st;
		job->prefix_up = prefix;
		job->prefix_seg = o.prefix_seg;
		job->first = first;
		job->kind = code == JF_FLAT_GROUP ? 2 : 3;
		job->ffr = code == JF_FLAT_GROUP ? fr : o.ffr;
		return first;
	}
	if (code == JF_CYCLE || code == JF_ZERO)
		goto zero_obj;
	if (!first)
		sb_str(j->b, j->comma);
	json_escape_prefixed(j->b, prefix, o.kname);
	sb_str(j->b, j->colon);
	if (o.rt->kind == CAPN_DYN_DATA && f->json_data != 0)
		json_data_value(j, &o.v, f->json_data);
	else if (!capn_json_plain(js) &&
	         f->type.kind == CAPN_DYN_PARAM && o.rt->kind == CAPN_DYN_ENUM &&
	         capn_json_enum_collide(o.rt->en)) {
		j->b->err = 1;
		return first;
	} else {
		job->kind = 1;
		job->rt = o.rt;
		job->ffr = o.ffr;
		job->v = o.v;
		return 0;
	}
	return 0;
zero_obj:
	if (!first)
		sb_str(j->b, j->comma);
	json_escape_prefixed(j->b, prefix, o.kname);
	sb_str(j->b, j->colon);
	{
		capn_ptr z;

		if (o.rt->st == NULL || capn_json_zero_ptr(js, o.rt->st, &z) != 0)
			j->b->err = 1;
		else {
			o.v.p = z;
			job->kind = 1;
			job->rt = o.rt;
			job->ffr = o.ffr;
			job->v = o.v;
			return 0;
		}
	}
	return 0;
}

/* Compact mode leaves each field in the buffer.
 * The field is read, then the nested document is written. */
static int emit_span(struct jctx *j, const struct capn_dyn_struct *s, capn_ptr st,
                     const struct capn_dyn_field *f, const struct frame *fr,
                     const struct capn_json_pre *prefix, const char *key_over,
                     int first, int active,
                     const struct capn_json_path *path,
                     const struct capn_json_zero *zeros)
{
	struct emit_job job;
	struct capn_json_pre node;
	const struct capn_json_pre *joined;

	first = json_emit_field(j, s, st, f, fr, prefix, key_over, first, active,
	                        &job, zeros);
	/* This frame owns the child call, so the new piece lives here. */
	joined = job.prefix_up;
	if (job.prefix_seg != NULL) {
		node.up = job.prefix_up;
		node.s = job.prefix_seg;
		joined = &node;
	}
	if (job.kind == 1) {
		json_value(j, job.rt, job.ffr, &job.v, path, zeros);
		first = 0;
	} else if (job.kind == 2) {
		/* A group reuses the parent bytes, so the path has no new node.
		 * A flatten cycle through the group stops the way a pointer
		 * cycle stops: no document, and decode_err is 1. */
		first = json_fields_at(j, job.rt->st, &job.st, job.ffr, joined,
		                       job.first, path, zeros, 1, s);
	} else if (job.kind == 3) {
		struct frame nf;

		/* A pointer back to a struct already on the path stops.
		 * The field walk records this child when its body is its own. */
		if (capn_json_cycle(job.js, &job.st, &job.v.p, 1,
		                    job.rt->st->pointers) != 0) {
			j->b->err = 1;
			first = job.first;
		} else {
			int bumped = 0;
			int cyc = flatten_cycles(j->js, job.rt->st, s);

			/* Codes 1 and 3 are a flatten cycle that reaches a
			 * type already on this walk. The document drops here.
			 * dup_ok stays put, so a repeated key cannot slip
			 * through. A self-typed flatten is code 2 and still
			 * allows duplicate keys. A null self-flatten under a
			 * different parent leaves those keys as real names. */
			if (cyc == 1 || cyc == 3) {
				if (j->js != NULL)
					j->js->bad = 1;
				j->b->err = 1;
				first = job.first;
			} else {
				if (cyc == 2 && j->js != NULL &&
				    (job.rt->st == s ||
				     !null_self_flat(&job.v.p, job.rt->st))) {
					j->js->dup_ok++;
					bumped = 1;
				}
				enter_struct(&nf, job.rt, job.ffr);
				first = json_fields_at(j, job.rt->st, &job.v.p, &nf, joined,
				                       job.first, path, zeros, 0, NULL);
				if (bumped)
					j->js->dup_ok--;
			}
		}
	}
	return first;
}


/* Compact and pretty share one field walk. pretty 0 writes the buffer.
 * pretty 1 fills pieces. */
struct jvisit {
	int pretty;
	struct jctx *j;
	int first;
	struct piece *out;
	int cap;
	int *at;
	int *child_multi;
	int sub_indent;
	const struct capn_dyn_struct *s;
	capn_ptr st;
	const struct frame *fr;
	const struct capn_json_pre *prefix;
	const struct capn_json_path *path;
	const struct capn_json_zero *zeros;
	struct capn_jstate *js;
};

static int json_visit_fields(struct jvisit *v);

static int json_fields_at(struct jctx *j, const struct capn_dyn_struct *s,
                          capn_ptr *st, const struct frame *fr,
                          const struct capn_json_pre *prefix, int first,
                          const struct capn_json_path *path,
                          const struct capn_json_zero *zeros, int local,
                          const struct capn_dyn_struct *group_parent)
{
	struct capn_json_path node;
	const struct capn_json_path *down = path;
	struct capn_json_zero znode;
	const struct capn_json_zero *downz = zeros;
	struct capn_jstate *state = j->js;
	int linked = 0;

	/* Every entered struct is checked here, including one reached
	 * after a cyclic sibling. A flatten continuation passes local 0.
	 * json_dup applies on an object entry.
	 * A group parent is set only for a flattened group. A cycle
	 * through that group writes no document. */
	if (group_parent != NULL && group_flat_blocked(j->js, s, group_parent)) {
		j->b->err = 1;
		return first;
	}
	if (local && j->js != NULL && !j->js->plain && s->json_dup) {
		j->js->bad = 1;
		j->b->err = 1;
		return first;
	}
	/* The object entry is local with a null group parent. That call
	 * already ran field_names_clash and armed the key frame.
	 * A group flatten passes its parent, and a pointer flatten
	 * passes local 0. Those children are still unchecked, so the
	 * name check runs here. */
	if (!(local && group_parent == NULL)) {
		int c = field_names_clash(j->js, j->b, s, NULL);

		if (c != 0) {
			j->b->err = 1;
			return first;
		}
	}
	/* Each struct type records one zero image, at any depth.
	 * A repeated type stops. A new type is recorded on this frame. */
	if (st->seg == NULL) {
		if (j->js == NULL || capn_json_zero_seen(j->js, zeros, s))
			return first;
		znode.type = s;
		znode.up = zeros;
		downz = &znode;
	}
	/* A group reuses the parent bytes, so this frame adds no node.
	 * An earlier struct with these bytes is a back edge. */
	if (state != NULL && st->data != NULL &&
	    (path == NULL || path->data != st->data)) {
		node.data = st->data;
		node.up = path;
		{
			int rc = path_step(state, node.data, 1);

			if (rc > 0) {
				if (state->cycle != NULL)
					*state->cycle = 1;
				state->bad = 1;
				j->b->err = 1;
				return first;
			}
			if (rc != 0) {
				j->b->err = 1;
				return first;
			}
		}
		down = &node;
		linked = 1;
	}
	{
		struct jvisit vis;

		memset(&vis, 0, sizeof vis);
		vis.j = j;
		vis.first = first;
		vis.s = s;
		vis.st = *st;
		vis.fr = fr;
		vis.prefix = prefix;
		vis.path = down;
		vis.zeros = downz;
		vis.js = state;
		first = json_visit_fields(&vis);
	}
	if (linked)
		path_step(state, node.data, 2);
	if (capn_json_failed(j->js))
		j->b->err = 1;
	return first;
}

/* Pretty JSON follows JsonCodec::encodeList. One line uses ", " between
 * items. Several items break when one is already multi-line or any item
 * is longer than 50 bytes: a space or a newline-indent before the first,
 * ",\n" plus indent between items, and a space before the closer. */


static struct piece json_join(struct piece *elems, int n, int child_multi, int indent,
                              int *multiline, int has_prefix, char open_ch, char close_ch)
{
	size_t maxc = 0;
	int i, brk, padn;
	struct sb b;

	for (i = 0; i < n; i++) {
		if (elems[i].s == NULL)
			return piece_fail();
		if (elems[i].n > maxc)
			maxc = elems[i].n;
	}
	brk = n > 1 && (child_multi || maxc > 50);
	memset(&b, 0, sizeof b);
	sb_add(&b, &open_ch, 1);
	if (multiline != NULL)
		*multiline = brk || child_multi;
	padn = (indent + 1) * 2;
	if (padn < 0)
		padn = 0;
	for (i = 0; i < n; i++) {
		if (brk && i == 0) {
			sb_str(&b, has_prefix ? "\n" : " ");
			if (has_prefix)
				sb_spaces(&b, padn);
		} else if (i != 0) {
			sb_str(&b, brk ? ",\n" : ", ");
			if (brk)
				sb_spaces(&b, padn);
		}
		sb_add(&b, elems[i].s, elems[i].n);
	}
	if (brk)
		sb_str(&b, " ");
	sb_add(&b, &close_ch, 1);
	if (b.err) {
		free(b.buf);
		return piece_fail();
	}
	return piece_from_sb(&b);
}

static struct piece json_pretty_value(struct capn_jstate *js, const struct capn_dyn_type *t,
                                      const struct frame *fr, struct dv *v, int indent,
                                      int *multiline, int has_prefix,
                                      const struct capn_json_path *path,
                                      const struct capn_json_zero *zeros);
static struct piece json_pretty_struct(const struct capn_dyn_struct *s, capn_ptr st,
                                       const struct frame *fr, int indent, int *multiline,
                                       int has_prefix, const struct capn_json_path *path,
                                       const struct capn_json_zero *zeros,
                                       struct capn_jstate *js);
static int json_count_fields(const struct capn_dyn_struct *s, capn_ptr *st,
                             const struct frame *fr,
                             const struct capn_json_count *up,
                             struct capn_jstate *js, int *joins);
static int json_count_one(const struct capn_dyn_struct *s, capn_ptr *st,
                          const struct capn_dyn_field *f, const struct frame *fr,
                          int active, const struct capn_json_count *up,
                          struct capn_jstate *js)
{
	struct jopen o;
	int code;

	/* The count and the writers share one field decision. */
	code = json_open_field(js, s, *st, f, fr, NULL, active, NULL, 1, &o);
	if (code == JF_FLAT_GROUP) {
		if (group_flat_blocked(js, o.rt->st, s))
			return 0;
		return json_count_fields(o.rt->st, st, fr, up, js, NULL);
	}
	if (code == JF_FLAT_PTR) {
		struct frame nf;

		enter_struct(&nf, o.rt, o.ffr);
		/* The fill is skipped when the count is zero, so this walk
		 * is the one that sees the cycle. Codes 1 and 3 drop the
		 * document. A self-typed edge stays in the count. */
		if (js != NULL) {
			int cyc = flatten_cycles(js, o.rt->st, s);

			if (cyc == 1 || cyc == 3) {
				js->bad = 1;
				return 0;
			}
		}
		return json_count_fields(o.rt->st, &o.v.p, &nf, up, js, NULL);
	}
	if (code == JF_CUT_ARM) {
		if (js != NULL)
			js->union_cut = 1;
		return 0;
	}
	if (code == JF_SKIP || code == JF_CYCLE)
		return 0;
	return 1;
}

static int json_count_fields(const struct capn_dyn_struct *s, capn_ptr *st,
                             const struct frame *fr,
                             const struct capn_json_count *up,
                             struct capn_jstate *js, int *joins)
{
	int i, n = 0;
	const struct capn_dyn_field *u;
	int cut;
	int gate;
	struct capn_json_count node;

	cut = capn_json_count_enter(st, fr, up, &node, js, s->pointers);
	if (cut) {
		/* The field walk stops. The caller still arms the key frame,
		 * so the flatten bit is recorded here. */
		if (joins != NULL)
			*joins = field_joins(s);
		return cut == 1 ? 1 : 0;
	}
	capn_resolve(st);
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];

		/* Same predicate as field_joins, on the walk that already
		 * loads each field. A second scan stays off this path. */
		if (joins != NULL && f->json_flatten &&
		    f->type.kind == CAPN_DYN_STRUCT && f->type.st != NULL)
			*joins = 1;
		if (f->discriminant == CAPN_DYN_NO_DISCRIMINANT)
			n += json_count_one(s, st, f, fr, 0, &node, js);
	}
	u = active_union_field(s, *st);
	if (u == NULL)
		return capn_json_count_leave(up, n, js);
	if (!capn_json_plain(js) && s->json_has_disc && s->json_disc_name != NULL)
		n++;
	if (s->json_has_disc && u->type.kind == CAPN_DYN_VOID)
		return capn_json_count_leave(up, n, js);
	if (capn_json_plain(js)) {
		gate = capn_json_plain_count(s, st, u, 1, fr, js);
		if (gate > 0) {
			/* The value read is the charge a base count records.
			 * The field stays one entry. A struct arm is left unwalked.
			 * A pointer read at nesting 0 is omitted, so the count leaves it out. */
			if (st->nesting_valid && st->nesting == 0 && !u->is_group &&
			    (u->type.kind == CAPN_DYN_STRUCT ||
			     u->type.kind == CAPN_DYN_LIST)) {
				/* The count returns before the field open.
				 * A present pointer word sets union_cut. */
				if (js != NULL &&
				    u->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
				    !capn_json_word_zero(st, u->offset, js))
					js->union_cut = 1;
				return capn_json_count_leave(up, n, js);
			}
			if (u->type.kind == CAPN_DYN_TEXT ||
			    u->type.kind == CAPN_DYN_DATA ||
			    u->type.kind == CAPN_DYN_LIST)
				json_count_one(s, st, u, fr, 1, &node, js);
			return capn_json_count_leave(up, n + 1, js);
		}
		if (gate < 0)
			return capn_json_count_leave(up, n, js);
	}
	return capn_json_count_leave(up, n + json_count_one(s, st, u, fr, 1, &node, js), js);
}


static int json_push_field(struct capn_jstate *js, struct piece *out, int cap,
                           int *at, const struct capn_json_pre *prefix,
                           const char *key, struct piece val)
{
	struct sb b;

	if (val.s == NULL)
		return -1;
	if (*at >= cap) {
		free(val.s);
		return -1;
	}
	memset(&b, 0, sizeof b);
	json_escape_prefixed(&b, prefix, key);
	sb_str(&b, ": ");
	sb_add(&b, val.s, val.n);
	free(val.s);
	out[*at] = piece_from_sb(&b);
	if (out[*at].s == NULL)
		return -1;
	/* The key is the leading span of this sealed piece. */
	if (key_note(js, out[*at].s, 0, js != NULL && js->dup_ok > 0) != 0) {
		free(out[*at].s);
		out[*at].s = NULL;
		return -1;
	}
	(*at)++;
	return 0;
}

static int json_fill_fields(const struct capn_dyn_struct *s, capn_ptr st,
                            const struct frame *fr, const struct capn_json_pre *prefix,
                            int sub_indent,
                            struct piece *out, int cap, int *at, int *child_multi,
                            const struct capn_json_path *path,
                            const struct capn_json_zero *zeros,
                            struct capn_jstate *js);

static int json_fill_one(const struct capn_dyn_struct *s, capn_ptr st,
                         const struct capn_dyn_field *f, const struct frame *fr,
                         const struct capn_json_pre *prefix, const char *key_over,
                         int sub_indent,
                         struct piece *out, int cap, int *at, int *child_multi,
                         int active, const struct capn_json_path *path,
                         const struct capn_json_zero *zeros,
                         struct capn_jstate *js)
{
	struct jopen o;
	struct piece val;
	int code;

	code = json_open_field(js, s, st, f, fr, key_over, active, zeros, 0, &o);
	if (code == JF_SKIP)
		return 0;
	if (code == JF_NULLKEY) {
		struct sb b;

		memset(&b, 0, sizeof b);
		sb_str(&b, "null");
		val = piece_from_sb(&b);
		return json_push_field(js, out, cap, at, prefix, o.kname, val);
	}
	if (code == JF_CUT_ARM) {
		js->bad = 1;
		js->union_cut = 1;
		return -1;
	}
	if (code == JF_FLAT_GROUP || code == JF_FLAT_PTR) {
		struct capn_json_pre node;
		const struct capn_json_pre *joined = prefix;
		int rc;

		if (o.prefix_seg != NULL) {
			node.up = prefix;
			node.s = o.prefix_seg;
			joined = &node;
		}
		if (code == JF_FLAT_GROUP) {
			if (group_flat_blocked(js, o.rt->st, s))
				return -1;
			return json_fill_fields(o.rt->st, o.st, fr, joined, sub_indent, out,
			                        cap, at, child_multi, path, zeros, js);
		}
		{
			struct frame nf;
			int bumped = 0;

			enter_struct(&nf, o.rt, o.ffr);
			if (capn_json_cycle(js, &o.st, &o.v.p, 1,
			                    o.rt->st->pointers) != 0)
				return -1;
			if (js != NULL) {
				int cyc = flatten_cycles(js, o.rt->st, s);

				/* Codes 1 and 3 drop the document inside this
				 * walk. dup_ok is not raised, so repeated keys
				 * under an outer parent do not stay. Code 2 is
				 * the self-typed allowance. */
				if (cyc == 1 || cyc == 3) {
					js->bad = 1;
					return -1;
				}
				if (cyc == 2 &&
				    (o.rt->st == s ||
				     !null_self_flat(&o.v.p, o.rt->st))) {
					js->dup_ok++;
					bumped = 1;
				}
			}
			rc = json_fill_fields(o.rt->st, o.v.p, &nf, joined, sub_indent, out,
			                      cap, at, child_multi, path, zeros, js);
			if (bumped)
				js->dup_ok--;
			return rc;
		}
	}
	if (code == JF_CYCLE)
		return -1;
	if (code == JF_ZERO) {
		capn_ptr z;

		if (capn_json_zero_ptr(js, o.rt->st, &z) != 0)
			return -1;
		o.v.p = z;
	}
	if (o.rt->kind == CAPN_DYN_DATA && f->json_data != 0) {
		struct sb b;
		struct jctx j;

		memset(&b, 0, sizeof b);
		memset(&j, 0, sizeof j);
		j.b = &b;
		j.js = js;
		j.colon = ":";
		j.comma = ",";
		json_data_value(&j, &o.v, f->json_data);
		val = piece_from_sb(&b);
	} else if (!capn_json_plain(js) &&
	           f->type.kind == CAPN_DYN_PARAM && o.rt->kind == CAPN_DYN_ENUM &&
	           capn_json_enum_collide(o.rt->en)) {
		return -1;
	} else if (f->is_group) {
		val = json_pretty_struct(o.rt->st, o.v.p, fr, sub_indent, child_multi, 1,
		                         path, zeros, js);
	} else if (o.rt->kind == CAPN_DYN_STRUCT && o.rt->st != NULL) {
		struct frame nf;

		enter_struct(&nf, o.rt, o.ffr);
		val = json_pretty_struct(o.rt->st, o.v.p, &nf, sub_indent, child_multi, 1,
		                         path, zeros, js);
	} else {
		val = json_pretty_value(js, o.rt, o.ffr, &o.v, sub_indent, child_multi, 1,
		                        path, zeros);
	}
	if (val.s == NULL && val.n != 0 && js != NULL)
		js->oom = 1;
	return json_push_field(js, out, cap, at, prefix, o.kname, val);
}

static int json_visit_one(struct jvisit *v, const struct capn_dyn_field *f,
                          const char *key, int active)
{
	if (v->pretty)
		return json_fill_one(v->s, v->st, f, v->fr, v->prefix, key,
		                     v->sub_indent, v->out, v->cap, v->at,
		                     v->child_multi, active, v->path, v->zeros,
		                     v->js);
	v->first = emit_span(v->j, v->s, v->st, f, v->fr, v->prefix, key,
	                     v->first, active, v->path, v->zeros);
	return v->j->b->err ? -1 : 0;
}

static int json_visit_disc(struct jvisit *v, const struct capn_dyn_field *u)
{
	if (v->pretty) {
		struct dv tag;
		struct piece val;
		const struct capn_dyn_type text = {.kind = CAPN_DYN_TEXT};

		memset(&tag, 0, sizeof tag);
		tag.text.str = json_key(u);
		tag.text.len = (int) strlen(tag.text.str);
		val = json_pretty_value(v->js, &text, NULL, &tag, v->sub_indent,
		                        v->child_multi, 1, v->path, v->zeros);
		return json_push_field(v->js, v->out, v->cap, v->at, v->prefix,
		                       v->s->json_disc_name, val);
	}
	if (!v->first)
		sb_str(v->j->b, v->j->comma);
	json_escape_prefixed(v->j->b, v->prefix, v->s->json_disc_name);
	sb_str(v->j->b, v->j->colon);
	{
		const char *nm = json_key(u);

		if (nm == NULL)
			nm = "";
		json_escape(v->j->b, nm, (int) strlen(nm));
	}
	v->first = 0;
	return 0;
}

/* One walk for the compact buffer and the pretty piece list.
 * A plain struct writes the active arm and the non-union fields.
 * An annotated struct writes the non-union fields, then the
 * discriminator, then the active arm. */
static int json_visit_fields(struct jvisit *v)
{
	int i;
	const struct capn_dyn_field *u;
	struct capn_jstate *js = v->js;
	int stop;

	capn_resolve(&v->st);
	stop = v->pretty ? -1 : v->first;
	if (js != NULL && js->plain) {
		u = active_union_field(v->s, v->st);
		for (i = 0; i < v->s->nfields; i++) {
			if (u != &v->s->fields[i] &&
			    v->s->fields[i].discriminant != CAPN_DYN_NO_DISCRIMINANT)
				continue;
			if (u == &v->s->fields[i] && v->s->json_has_disc &&
			    u->type.kind == CAPN_DYN_VOID)
				continue;
			if (json_visit_one(v, &v->s->fields[i], NULL,
			                   u == &v->s->fields[i]) != 0)
				return stop;
		}
		return v->pretty ? 0 : v->first;
	}
	for (i = 0; i < v->s->nfields; i++) {
		if (v->s->fields[i].discriminant != CAPN_DYN_NO_DISCRIMINANT)
			continue;
		if (json_visit_one(v, &v->s->fields[i], NULL, 0) != 0)
			return stop;
	}
	u = active_union_field(v->s, v->st);
	if (u == NULL)
		return v->pretty ? 0 : v->first;
	if (!capn_json_plain(js) && v->s->json_has_disc &&
	    v->s->json_disc_name != NULL) {
		if (json_visit_disc(v, u) != 0)
			return stop;
	}
	if (v->s->json_has_disc && u->type.kind == CAPN_DYN_VOID)
		return v->pretty ? 0 : v->first;
	if (!capn_json_plain(js) && v->s->json_has_disc &&
	    v->s->json_disc_value != NULL) {
		if (json_visit_one(v, u, v->s->json_disc_value, 1) != 0)
			return stop;
		return v->pretty ? 0 : v->first;
	}
	if (json_visit_one(v, u, NULL, 1) != 0)
		return stop;
	return v->pretty ? 0 : v->first;
}

static int json_fill_fields(const struct capn_dyn_struct *s, capn_ptr st,
                            const struct frame *fr, const struct capn_json_pre *prefix,
                            int sub_indent,
                            struct piece *out, int cap, int *at, int *child_multi,
                            const struct capn_json_path *path,
                            const struct capn_json_zero *zeros,
                            struct capn_jstate *js)
{
	struct jvisit vis;

	/* A clash sets bad in the name walk. A negative result is out
	 * of memory: oom is set and bad stays clear. */
	if (field_names_clash(js, NULL, s, NULL) != 0)
		return -1;
	memset(&vis, 0, sizeof vis);
	vis.pretty = 1;
	vis.out = out;
	vis.cap = cap;
	vis.at = at;
	vis.child_multi = child_multi;
	vis.sub_indent = sub_indent;
	vis.s = s;
	vis.st = st;
	vis.fr = fr;
	vis.prefix = prefix;
	vis.path = path;
	vis.zeros = zeros;
	vis.js = js;
	return json_visit_fields(&vis);
}

/* js is an argument. Each frame reads the encode state from that pointer. */

static struct piece json_pretty_list(struct capn_jstate *js, const struct capn_dyn_type *t,
                                     const struct frame *fr, capn_ptr list, int indent,
                                     int *multiline, int has_prefix,
                                     const struct capn_json_path *path,
                                     const struct capn_json_zero *zeros)
{
	const struct frame *efr = fr;
	const struct capn_dyn_type *et = resolve(t->elem, &efr);
	struct piece *elems = NULL;
	struct piece body;
	int i, n, sub, child = 0, filled = 0;

	capn_resolve(&list);
	n = capn_ptr_len(list);
	if (n < 0)
		n = 0;
	if (!capn_json_plain(js) && n > 0 && capn_json_ann_bad(et))
		return piece_fail();
	sub = indent + (n > 1);
	if (n > 0) {
		elems = (struct piece *) calloc((size_t) n, sizeof *elems);
		if (elems == NULL) {
			if (js != NULL)
				js->oom = 1;
			return piece_fail();
		}
		{
		char slot;
		struct capn_json_path node;
		const struct capn_json_path *down = path;

		if (js != NULL) {
			node.data = &slot;
			node.up = path;
			down = &node;
		}
		for (i = 0; i < n; i++) {
			struct dv ev;
			json_elem_value(list, et, i, &ev, js);
			/* A nesting stop leaves the element unread.
			 * The zero image stays out of the list.
			 * decode_err is 1 and the prefix stays. */
			if (ev.cut == 1 && et->kind == CAPN_DYN_STRUCT) {
				if (list.seg != NULL && list.seg->capn != NULL)
					list.seg->capn->decode_err = 1;
				break;
			}
			elems[filled] = json_pretty_value(js, et, efr, &ev, sub, &child, 0, down,
			                                  zeros);
			if (elems[filled].s == NULL || (js != NULL && js->bad)) {
				if (elems[filled].s == NULL && elems[filled].n != 0 && js != NULL)
					js->oom = 1;
				pieces_free(elems, n);
				return piece_fail();
			}
			filled++;
		}
		}
	}
	body = json_join(elems, filled, child, indent, multiline, has_prefix, '[', ']');
	pieces_free(elems, n);
	if (body.s == NULL && body.n != 0 && js != NULL)
		js->oom = 1;
	return body;
}

static struct piece json_pretty_value(struct capn_jstate *js, const struct capn_dyn_type *t,
                                      const struct frame *fr, struct dv *v, int indent,
                                      int *multiline, int has_prefix,
                                      const struct capn_json_path *path,
                                      const struct capn_json_zero *zeros)
{
	switch (t->kind) {
	case CAPN_DYN_LIST:
		return json_pretty_list(js, t, fr, v->p, indent, multiline, has_prefix,
		                        path, zeros);
	case CAPN_DYN_STRUCT:
		if (t->st == NULL)
			return capn_json_leaf(js, t, fr, v);
		{
			struct frame nf;
			enter_struct(&nf, t, fr);
			return json_pretty_struct(t->st, v->p, &nf, indent, multiline,
			                          has_prefix, path, zeros, js);
		}
	default:
		return capn_json_leaf(js, t, fr, v);
	}
}

struct key_frame {
	size_t gen;
	int flag;
	int joins;
	uint32_t own_at;
};

static int key_flush_kone(struct capn_jstate *js);

/* joins is already known. The pretty count loop records it.
 * The compact name walk records it. Neither path scans again.
 * The body of both encoders sits between the open and the leave,
 * and every exit runs the leave, so those two stay separate. */
static void key_open(struct capn_jstate *js, struct key_frame *f, int joins)
{
	f->gen = 0;
	f->flag = 0;
	f->joins = 0;
	f->own_at = 0;
	if (js == NULL)
		return;
	f->gen = js->key_gen;
	f->flag = js->key_log;
	if (js->plain)
		joins = 0;
	f->joins = joins;
	if (f->joins) {
		/* A parent key still sitting in kone belongs to the parent
		 * range. Flush it before this object's range starts. */
		key_flush_kone(js);
		f->own_at = js->keys.own_n;
		js->key_gen = f->gen + 1;
		js->key_log = 1;
	} else
		js->key_log = 0;
}

/* Pop the key frame, then drop this struct from the path.
 * pushed and linked are known only at the end of the encode,
 * so both steps stay in this one function. */
static void key_leave(struct capn_jstate *js, const struct key_frame *f,
                      int pushed, int linked, const void *data)
{
	if (pushed && js != NULL) {
		if (f->joins)
			key_release(js, f->own_at);
		js->key_gen = f->gen;
		js->key_log = f->flag;
	}
	if (linked)
		path_step(js, data, 2);
}

static struct piece json_pretty_struct(const struct capn_dyn_struct *s, capn_ptr st,
                                       const struct frame *fr, int indent, int *multiline,
                                       int has_prefix, const struct capn_json_path *path,
                                       const struct capn_json_zero *zeros,
                                       struct capn_jstate *js)
{
	struct capn_jstate *pjs = js;
	struct capn_json_path node;
	const struct capn_json_path *down = path;
	struct capn_json_zero znode;
	const struct capn_json_zero *downz = zeros;
	struct piece *elems = NULL;
	int linked = 0;
	int pushed = 0;
	struct piece body;

	node.data = NULL;
	int n = 0, sub, child = 0, at = 0, prior;
	struct key_frame kf;

	if (pjs != NULL && !pjs->plain && s->json_dup) {
		pjs->bad = 1;
		return piece_fail();
	}
	if (pjs != NULL && st.data != NULL &&
	    (path == NULL || path->data != st.data)) {
		int rc;

		node.data = st.data;
		node.up = path;
		rc = path_enter(pjs, node.data);
		if (rc > 0)
			return piece_fail();
		if (rc != 0)
			return piece_fail();
		down = &node;
		linked = 1;
	}
	if (st.seg == NULL) {
		if (pjs == NULL || capn_json_zero_seen(pjs, zeros, s)) {
			body = piece_fail();
			goto leave;
		}
		znode.type = s;
		znode.up = zeros;
		downz = &znode;
	}
	prior = pjs != NULL && pjs->union_cut;
	{
		int joins = 0;

		n = json_count_fields(s, &st, fr, NULL, js, &joins);
		if (pjs != NULL && (pjs->bad || pjs->oom)) {
			body = piece_fail();
			goto leave;
		}
		sub = indent + (n > 1);
		/* The count loop already recorded a flatten field. */
		key_open(pjs, &kf, joins);
		pushed = 1;
	}
	/* The base encoder fills when the count is greater than 0.
	 * A zero count leaves the fill off, and the pointer is charged once.
	 * A nesting stop on an active arm sets union_cut.
	 * The plain count sets union_cut and returns before the field open.
	 * This struct fills when its count set the flag, and the write records the cut.
	 * A later zero count stays unfilled when an earlier struct set the flag.
	 * The struct is still checked. The result is stored on its pointer. */
	if (n > 0 || (pjs != NULL && pjs->union_cut && !prior)) {
		if (n > 0) {
			elems = (struct piece *) calloc((size_t) n, sizeof *elems);
			if (elems == NULL) {
				if (pjs != NULL)
					pjs->oom = 1;
				body = piece_fail();
				body.n = 1;
				goto leave;
			}
		}
		if (json_fill_fields(s, st, fr, NULL, sub, elems, n, &at, &child, down,
		                     downz, js) != 0 ||
		    at != n) {
			body = piece_fail();
			goto leave;
		}
	} else {
		int c = field_names_clash(pjs, NULL, s, NULL);

		if (c != 0) {
			body = piece_fail();
			goto leave;
		}
	}
	body = json_join(elems, n, child, indent, multiline, has_prefix, '{', '}');
	if (body.s == NULL && body.n != 0 && pjs != NULL)
		pjs->oom = 1;
leave:
	key_leave(pjs, &kf, pushed, linked, node.data);
	pieces_free(elems, n);
	return body;
}

struct capn_schema_link {
	const struct capn_dyn_struct *s;
	const struct capn_schema_link *up;
};

static int schema_on(const struct capn_schema_link *n, const struct capn_dyn_struct *s)
{
	for (; n != NULL; n = n->up) {
		if (n->s == s)
			return 1;
	}
	return 0;
}

static int capn_json_flatten_ok(const struct capn_dyn_field *f,
                                const struct capn_dyn_type *rt);

static unsigned hash_bytes(const unsigned char *s, size_t n)
{
	unsigned h = 2166136261u;

	while (n > 0) {
		h ^= *s++;
		h *= 16777619u;
		n--;
	}
	return h;
}

static unsigned oa_hash_key(struct oa *t, const void *key);
static int oa_eq_key(struct oa *t, const void *a, const void *b);

static unsigned oa_hash_str(const void *key)
{
	const unsigned char *s = (const unsigned char *) key;
	unsigned h = 2166136261u;

	while (*s != 0) {
		h ^= *s++;
		h *= 16777619u;
	}
	return h;
}

static unsigned oa_hash_ptr(const void *key)
{
	uintptr_t x = (uintptr_t) key >> 3;

	x *= (uintptr_t) 0x9E3779B97F4A7C15ULL;
	/* Half the pointer width: 16 on ILP32, 32 on LP64. A 32-bit
	 * shift of a 32-bit uintptr_t is undefined. */
	return (unsigned) (x ^ (x >> (sizeof(uintptr_t) * 4)));
}

static int oa_eq_ptr(const void *a, const void *b)
{
	return a == b;
}

static int oa_eq_str(const void *a, const void *b)
{
	return strcmp((const char *) a, (const char *) b) == 0;
}

static unsigned oa_mix(struct oa *t, const void *key, size_t gen)
{
	unsigned h;

	if (t->kind == OA_KEY) {
		h = oa_hash_key(t, key);
		h ^= (unsigned) gen;
		h *= 16777619u;
	} else if (t->kind == OA_STR)
		h = oa_hash_str(key);
	else
		h = oa_hash_ptr(key);
	return h;
}

static int oa_same(struct oa *t, const void *a, const void *b)
{
	if (t->kind == OA_KEY)
		return oa_eq_key(t, a, b);
	if (t->kind == OA_STR)
		return oa_eq_str(a, b);
	return oa_eq_ptr(a, b);
}

/* text 0 binds pointer identity. text 1 binds string comparison. */
static void oa_bind(struct oa *t, int text)
{
	t->kind = text ? OA_STR : OA_PTR;
}

static void oa_live(struct oa *t, size_t slot)
{
	t->at[slot] = (uint32_t) t->n;
	t->ix[t->n] = (uint32_t) slot;
}

static void oa_put(struct oa *t, size_t slot, const void *key,
                   unsigned char tag, size_t gen, unsigned mixed)
{
	t->k[slot] = key;
	t->tag[slot] = tag;
	if (t->kind != OA_FLAT) {
		/* Key generations use gen. Names and the path set leave it unset. */
		if (t->gen != NULL)
			t->gen[slot] = gen;
		t->hsh[slot] = mixed;
		oa_live(t, slot);
	}
	t->n++;
}

static struct oa_hit oa_probe(struct oa *t, const void *key, size_t gen)
{
	struct oa_hit h;
	size_t mask = t->cap - 1;
	unsigned mix = oa_mix(t, key, gen);

	h.mixed = mix;
	h.found = 0;
	h.slot = (size_t) mix & mask;
	for (;;) {
		if (t->tag[h.slot] == 0)
			return h;
		if ((t->kind != OA_KEY || t->gen[h.slot] == gen) &&
		    oa_same(t, t->k[h.slot], key)) {
			h.found = 1;
			return h;
		}
		h.slot = (h.slot + 1) & mask;
	}
}

static int oa_blk_alloc(struct oa *t, size_t ncap, struct oa_blk *b)
{
	unsigned char *raw;
	size_t rest;
	int key = t->kind == OA_KEY;

	/* ncap is a multiple of 8, so each array stays aligned.
	 * A key table stores gen and the identity list. Names and the
	 * path set store the tag, the hash, and the live map.
	 * The flatten memo stores the tag only. */
	if (key)
		rest = ncap * (1 + sizeof(size_t) + 3 * sizeof(uint32_t) + sizeof(void *));
	else if (t->kind == OA_FLAT)
		rest = ncap;
	else
		rest = ncap * (1 + sizeof(unsigned) + 2 * sizeof(uint32_t));
	/* The first generation is the calloc a two-field name records.
	 * A grow is malloc: empty slots stay unread, so they stay uncleared. */
	if (ncap == 8)
		b->k = (const void **) calloc(ncap, sizeof *b->k);
	else
		b->k = (const void **) malloc(ncap * sizeof *b->k);
	raw = (unsigned char *) malloc(rest);
	if (b->k == NULL || raw == NULL) {
		free(b->k);
		free(raw);
		b->k = NULL;
		return -1;
	}
	memset(raw, 0, ncap);
	b->tag = raw;
	if (t->kind == OA_FLAT) {
		b->gen = NULL;
		b->own = NULL;
		b->hsh = NULL;
		b->ix = NULL;
		b->at = NULL;
	} else if (key) {
		b->gen = (size_t *) (raw + ncap);
		b->hsh = (unsigned *) (b->gen + ncap);
		b->ix = (uint32_t *) (b->hsh + ncap);
		b->at = b->ix + ncap;
		b->own = (const void **) (b->at + ncap);
	} else {
		b->gen = NULL;
		b->own = NULL;
		b->hsh = (unsigned *) (raw + ncap);
		b->ix = (uint32_t *) (b->hsh + ncap);
		b->at = b->ix + ncap;
	}
	return 0;
}

/* Clear one slot and drop the newest live entry. Both callers delete
 * that tail slot, so the live list shrinks by one and no other live
 * slot moves. An older key was seated before this slot existed, so
 * its probe does not cross the hole. */
static void oa_del(struct oa *t, size_t j)
{
	int key = t->kind == OA_KEY;

	if (t->n == 0)
		return;
	t->n--;
	t->k[j] = NULL;
	t->tag[j] = 0;
	if (key)
		t->gen[j] = 0;
	t->hsh[j] = 0;
}

static void oa_seat(struct oa *t, struct oa_blk *b, size_t ncap)
{
	size_t n = t->n;
	size_t mask = ncap - 1;
	size_t i;
	int key = t->kind == OA_KEY;

	if (t->ix == NULL) {
		for (i = 0; i < t->cap; i++) {
			unsigned mixed;
			size_t slot;

			if (t->tag[i] == 0)
				continue;
			mixed = t->kind == OA_STR ? oa_hash_str(t->k[i])
			                          : oa_hash_ptr(t->k[i]);
			slot = (size_t) mixed & mask;
			while (b->tag[slot] != 0)
				slot = (slot + 1) & mask;
			b->k[slot] = t->k[i];
			b->tag[slot] = t->tag[i];
		}
		return;
	}
	if (key && t->own_n > 0)
		memcpy(b->own, t->own, t->own_n * sizeof(void *));
	for (i = 0; i < n; i++) {
		size_t s = t->ix[i];
		unsigned mixed = t->hsh[s];
		size_t slot = (size_t) mixed & mask;

		while (b->tag[slot] != 0)
			slot = (slot + 1) & mask;
		b->k[slot] = t->k[s];
		b->tag[slot] = t->tag[s];
		if (t->gen != NULL)
			b->gen[slot] = t->gen[s];
		b->hsh[slot] = mixed;
		b->at[slot] = (uint32_t) i;
		b->ix[i] = (uint32_t) slot;
	}
}

static void oa_drop_live(struct oa *t, uint32_t base)
{
	if (t == NULL)
		return;
	/* base 0 owns every key. Empty tags drop the set. */
	if (base == 0) {
		if (t->cap != 0)
			memset(t->tag, 0, t->cap);
		t->n = 0;
		t->own_n = 0;
		return;
	}
	/* own_n is insertion order and ix is that same order, so the
	 * tail above base is this object's keys. Deleting that tail
	 * skips a second hash. */
	while (t->own_n > base) {
		size_t slot = t->ix[t->own_n - 1];

		t->own_n--;
		oa_del(t, slot);
	}
}

/* The new arrays are seated from the old ones, then the old ones are
 * freed. Both generations are outstanding only during that seat. */
static int oa_grow(struct oa *t)
{
	size_t ncap;
	struct oa_blk b;

	if (t->cap > 0 && t->cap > SIZE_MAX / 2)
		return -1;
	ncap = t->cap > 0 ? t->cap * 2 : 8;
	if (ncap > SIZE_MAX / sizeof(void *))
		return -1;
	if (oa_blk_alloc(t, ncap, &b) != 0)
		return -1;
	if (t->cap > 0)
		oa_seat(t, &b, ncap);
	free(t->k);
	free(t->tag);
	t->k = b.k;
	t->tag = b.tag;
	t->own = b.own;
	t->gen = b.gen;
	t->hsh = b.hsh;
	t->ix = b.ix;
	t->at = b.at;
	t->cap = ncap;
	return 0;
}

/* Insert key, or find it. prev is 0 on insert and the stored tag on a hit.
 * A hit returns before any grow, including when the count is five eighths.
 * An insert grows when the count is already five eighths.
 * cap is a power of two, so five eighths is an integer. */
static struct oa_res oa_enter(struct oa *t, const void *key, int tag, size_t gen)
{
	struct oa_res r;

	r.slot = -1;
	r.prev = 0;
	for (;;) {
		struct oa_hit h;

		if (t->cap == 0 && oa_grow(t) != 0)
			return r;
		/* One probe loop. Kind selects the hash and the compare. */
		h = oa_probe(t, key, gen);
		if (h.found) {
			r.slot = (ptrdiff_t) h.slot;
			r.prev = t->tag[h.slot];
			return r;
		}
		if (t->n < (t->cap >> 1) + (t->cap >> 3)) {
			oa_put(t, h.slot, key, (unsigned char) tag, gen, h.mixed);
			r.slot = (ptrdiff_t) h.slot;
			return r;
		}
		if (oa_grow(t) != 0)
			return r;
	}
}

/* 1 when a flatten field points back at this struct and the word is null.
 * The schema cycle has no wire edge. */
static int null_self_flat(const capn_ptr *p, const struct capn_dyn_struct *s)
{
	int i;

	if (s == NULL)
		return 0;
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = s->fields + i;

		if (f->is_group || !f->json_flatten)
			continue;
		if (f->type.kind != CAPN_DYN_STRUCT || f->type.st != s)
			continue;
		if (p == NULL || p->data == NULL || p->type == CAPN_NULL)
			return 1;
		if (capn_json_word_zero(p, f->offset, NULL))
			return 1;
	}
	return 0;
}

static void oa_free(struct oa *t)
{
	if (t == NULL)
		return;
	free(t->k);
	free(t->tag);
	memset(t, 0, sizeof *t);
}

/* Annotated selects json_name when the descriptor has one.
 * Plain selects the field name. A missing name is the empty string. */
static const char *field_key(const struct capn_dyn_field *f, int annotated)
{
	const char *n;

	n = (annotated && f->json_name != NULL) ? f->json_name : f->name;
	return n != NULL ? n : "";
}

/* 0 new, 1 clash, -1 out of memory. kind 2 may repeat kind 2. */
static int name_add(struct oa *tab, const char *s, int kind, struct capn_jstate *js)
{
	struct oa_res r;

	if (s == NULL)
		s = "";
	r = oa_enter(tab, s, kind, 0);
	if (r.slot < 0) {
		if (js != NULL)
			js->oom = 1;
		return -1;
	}
	if (r.prev == 0)
		return 0;
	if (kind == 2 && r.prev == 2)
		return 0;
	return 1;
}

static void oa_reset(struct oa *t)
{
	size_t i;

	if (t->n == 0)
		return;
	if (t->ix == NULL) {
		for (i = 0; i < t->cap; i++) {
			if (t->tag[i] == 0)
				continue;
			t->k[i] = NULL;
			t->tag[i] = 0;
		}
		t->n = 0;
		return;
	}
	for (i = 0; i < t->n; i++) {
		uint32_t slot = t->ix[i];

		t->k[slot] = NULL;
		t->tag[slot] = 0;
		if (t->gen != NULL)
			t->gen[slot] = 0;
	}
	t->n = 0;
}

/* op 0: 1 when data is on the live path.
 * op 1: 1 when already present, 0 inserted, -1 out of memory.
 * op 2: remove.
 * The first struct is path_one. A second struct allocates the set.
 * The set is pointer identity. A delete clears that slot. The
 * caller removes the newest key. The set doubles from cap 8.
 * An insert calls oa_enter once. That call probes the key. A probe
 * before it would walk the same key a second time. */
static int path_step(struct capn_jstate *js, const void *data, int op)
{
	struct oa *t;
	struct oa_hit hit;
	struct oa_res got;

	if (js == NULL || data == NULL)
		return 0;
	t = &js->path;
	if (op == 0) {
		if (js->path_one == data)
			return 1;
		if (t->cap == 0)
			return 0;
		hit = oa_probe(t, data, 0);
		return hit.found;
	}
	if (op == 2) {
		if (t->cap == 0) {
			if (js->path_one == data)
				js->path_one = NULL;
			return 0;
		}
		hit = oa_probe(t, data, 0);
		if (!hit.found)
			return 0;
		oa_del(t, hit.slot);
		return 0;
	}
	/* 1 means the pointer is already on the path. The caller
	 * reports a back edge. 0 means this call inserted it.
	 * oa_enter's prev is 0 on a new slot and the stored tag when
	 * the pointer is already present. */
	if (js->path_one == data)
		return 1;
	if (t->cap == 0 && js->path_one == NULL) {
		js->path_one = data;
		return 0;
	}
	if (t->cap == 0) {
		const void *first;

		first = js->path_one;
		js->path_one = NULL;
		got = oa_enter(t, first, 1, 0);
		if (got.slot < 0) {
			js->path_one = first;
			js->oom = 1;
			return -1;
		}
	}
	got = oa_enter(t, data, 1, 0);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	return got.prev != 0;
}

/* Link data on the path. 1 is a back edge: the cycle flag is set and
 * the state is marked bad. 0 means this call inserted it. -1 is oom.
 * Both struct encoders share this so the probe stays in one place. */
static int path_enter(struct capn_jstate *js, const void *data)
{
	int rc;

	if (js == NULL || data == NULL)
		return 0;
	rc = path_step(js, data, 1);
	if (rc > 0) {
		if (js->cycle != NULL)
			*js->cycle = 1;
		js->bad = 1;
	}
	return rc;
}

/* The used slots live in the blocks oa_free releases. */
static void path_clear(struct capn_jstate *js)
{
	if (js == NULL)
		return;
	oa_free(&js->path);
	js->path_one = NULL;
}

/* 1 when two field names clash, or a discriminator string matches a key.
 * Annotated selects json_name. Plain selects the field name.
 * A flatten field's own name is omitted: the names it contributes are
 * the child's. Two flattened members of one union may share a key.
 * Any other repeated name clashes, including two union arms.
 * A discriminator value drops the arm names from the annotated pass.
 * Discriminator strings are compared directly, with no table.
 * The first kept name stays outside the table.
 * A second distinct name places that table. */
static int kept_field(const struct capn_dyn_field *f, int ann, int hide)
{
	int arm = f->discriminant != CAPN_DYN_NO_DISCRIMINANT;

	if (hide && arm)
		return 0;
	if (ann && capn_json_flatten_ok(f, &f->type))
		return 0;
	return 1;
}

static int field_names_clash(struct capn_jstate *js, struct sb *b,
                             const struct capn_dyn_struct *s, int *joins_out)
{
	int i, ann, hide, rc, kind, one_kind, fresh, joins;
	const char *dn, *dv, *name, *one;
	const struct capn_dyn_field *f;
	struct oa local;
	struct oa *tab;
	struct oa *offline;

	if (s == NULL) {
		if (joins_out != NULL)
			*joins_out = 0;
		return 0;
	}
	if (b != NULL && b->err)
		return -1;
	if (clash_recall(js, s, &rc, joins_out)) {
		/* A stored clash marks the document bad. */
		if (rc > 0 && js != NULL)
			js->bad = 1;
		return rc;
	}
	joins = 0;
	rc = 0;
	/* A decode has no session table. The temporary lives on the
	 * stack. An allocation inside it returns -1, which the caller
	 * reports as out of memory. */
	offline = NULL;
	if (js == NULL) {
		memset(&local, 0, sizeof local);
		offline = &local;
	}
	ann = js == NULL || !js->plain;
	hide = ann && s->json_has_disc && s->json_disc_value != NULL;
	dn = dv = NULL;
	if (ann && s->json_has_disc) {
		dn = s->json_disc_name;
		dv = s->json_disc_value;
		if (dn != NULL && dv != NULL && strcmp(dn, dv) == 0)
			rc = 1;
	}
	/* Both discriminator strings are absent, so nothing can match. */
	if (rc == 0 && (dn != NULL || dv != NULL)) {
		for (i = 0; i < s->nfields; i++) {
			f = s->fields + i;
			if (!kept_field(f, ann, hide))
				continue;
			name = field_key(f, ann);
			if ((dn != NULL && strcmp(dn, name) == 0) ||
			    (dv != NULL && strcmp(dv, name) == 0)) {
				rc = 1;
				break;
			}
		}
	}
	if (rc != 0)
		goto finish;
	/* Every entered struct is checked here or answered from the memo.
	 * The first kept name stays outside the name table. */
	if (js != NULL) {
		tab = &js->names;
		if (tab->kind == 0)
			oa_bind(tab, 1);
	} else {
		tab = offline;
		oa_bind(tab, 1);
	}
	/* The first kept name stays outside the table on every struct.
	 * A second distinct name places the table, after the previous
	 * struct's names are cleared. */
	one = NULL;
	one_kind = 0;
	fresh = 1;
	for (i = 0; i < s->nfields; i++) {
		const char *cur;

		f = s->fields + i;
		/* Same predicate as field_joins. A flatten field is not a
		 * kept name, so the test stays in front of that skip. */
		if (f->json_flatten && f->type.kind == CAPN_DYN_STRUCT &&
		    f->type.st != NULL)
			joins = 1;
		if (!kept_field(f, ann, hide))
			continue;
		name = field_key(f, ann);
		cur = name != NULL ? name : "";
		/* A union arm with no JSON name may repeat a schema name.
		 * An empty string is an explicit name, so two empty names
		 * clash. An explicit JSON name is a real key and clashes. */
		kind = (f->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
		        f->json_name == NULL) ? 2 : 1;
		if (fresh && one == NULL) {
			one = cur;
			one_kind = kind;
			continue;
		}
		if (fresh) {
			struct oa_res got;

			if (strcmp(one, cur) == 0) {
				if (kind == 2 && one_kind == 2)
					continue;
				rc = 1;
				break;
			}
			if (tab->n > 0)
				oa_reset(tab);
			got = oa_enter(tab, one, one_kind, 0);
			if (got.slot < 0) {
				if (js != NULL)
					js->oom = 1;
				rc = -1;
				break;
			}
			one = NULL;
			fresh = 0;
		}
		rc = name_add(tab, cur, kind, js);
		if (rc != 0)
			break;
	}
finish:
	if (rc > 0 && !joins)
		joins = field_joins(s);
	if (offline != NULL)
		oa_free(offline);
	if (joins_out != NULL)
		*joins_out = joins;
	rc = clash_put(js, s, rc, joins);
	if (rc > 0 && js != NULL)
		js->bad = 1;
	return rc;
}

static size_t key_span(const char *s)
{
	size_t i;

	if (s == NULL || s[0] != '"')
		return 0;
	for (i = 1; s[i] != 0; i++) {
		if (s[i] == '\\' && s[i + 1] != 0) {
			i++;
			continue;
		}
		if (s[i] == '"')
			return i + 1;
	}
	return i;
}

static const char *key_text(struct oa *t, const void *key)
{
	if (t->doc != NULL && t->doc->buf != NULL)
		return t->doc->buf + (uintptr_t) key;
	return (const char *) key;
}

static unsigned oa_hash_key(struct oa *t, const void *key)
{
	const char *s = key_text(t, key);

	return hash_bytes((const unsigned char *) s, key_span(s));
}

static int oa_eq_key(struct oa *t, const void *a, const void *b)
{
	const char *sa = key_text(t, a);
	const char *sb = key_text(t, b);
	size_t na = key_span(sa);
	size_t nb = key_span(sb);

	return na == nb && (na == 0 || memcmp(sa, sb, na) == 0);
}

static const void *key_ptr(const char *ext, size_t off)
{
	if (ext != NULL)
		return ext;
	return (const void *) (uintptr_t) off;
}

static void key_bind(struct capn_jstate *js)
{
	if (js->keys.kind == OA_KEY)
		return;
	js->keys.kind = OA_KEY;
}

static void key_own_add(struct capn_jstate *js, const void *ptr, int prev)
{
	if (prev != 0)
		return;
	js->keys.own[js->keys.own_n++] = ptr;
}

/* 0 recorded, 1 clash, -1 out of memory.
 * kind 1 is a real key. kind 2 was written while dup_ok was set.
 * Two real keys of one object clash. A dup key may repeat a real key.
 * The first key of the encode stays in kone. The table appears for the second. */
static int key_note(struct capn_jstate *js, const char *ext, size_t off,
                    int is_dup)
{
	int kind = is_dup ? 2 : 1;
	struct oa_res got;
	const void *ptr;

	if (js == NULL || !js->key_log)
		return 0;
	if (js->keys.cap == 0 && !js->kone.on) {
		js->kone.on = 1;
		js->kone.ext = ext;
		js->kone.off = off;
		js->kone.meta = (uint8_t) kind;
		js->kone.gen = js->key_gen;
		return 0;
	}
	if (js->keys.cap == 0 &&
	    js->kone.gen == js->key_gen &&
	    oa_eq_key(&js->keys, key_ptr(js->kone.ext, js->kone.off),
	              key_ptr(ext, off))) {
		if (js->kone.meta == 1 && kind == 1) {
			js->bad = 1;
			return 1;
		}
		if (js->kone.meta == 2 && kind == 1) {
			js->kone.meta = 1;
			js->kone.ext = ext;
			js->kone.off = off;
		}
		return 0;
	}
	key_bind(js);
	if (key_flush_kone(js) != 0)
		return -1;
	ptr = key_ptr(ext, off);
	got = oa_enter(&js->keys, ptr, kind, js->key_gen);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	key_own_add(js, ptr, got.prev);
	if (got.prev == 1 && kind == 1) {
		js->bad = 1;
		return 1;
	}
	if (got.prev == 2 && kind == 1) {
		js->keys.k[got.slot] = ptr;
		js->keys.tag[got.slot] = 1;
	}
	return 0;
}

static int key_flush_kone(struct capn_jstate *js)
{
	struct oa_res got;
	const void *ptr;

	if (js == NULL || !js->kone.on)
		return 0;
	key_bind(js);
	ptr = key_ptr(js->kone.ext, js->kone.off);
	got = oa_enter(&js->keys, ptr, js->kone.meta, js->kone.gen);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	key_own_add(js, ptr, got.prev);
	js->kone.on = 0;
	return 0;
}

/* Drop the keys this object inserted. Those keys are the tail of the
 * live list, so the release removes that tail and does not hash them. */
static void key_release(struct capn_jstate *js, uint32_t base)
{
	if (js->kone.on && js->kone.gen == js->key_gen)
		js->kone.on = 0;
	oa_drop_live(&js->keys, base);
}

static int field_joins(const struct capn_dyn_struct *s)
{
	int i;

	if (s == NULL)
		return 0;
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];

		if (f->json_flatten && f->type.kind == CAPN_DYN_STRUCT && f->type.st != NULL)
			return 1;
	}
	return 0;
}

/* The json_flatten bit decides for every descriptor.
 * A resolved struct with the bit set is flattened.
 * A hand-built descriptor stores the bit its builder sets.
 * rt is the resolved type. The key scan uses the bit itself. */
static int capn_json_flatten_ok(const struct capn_dyn_field *f,
                                const struct capn_dyn_type *rt)
{
	if (f == NULL || rt == NULL || !f->json_flatten)
		return 0;
	return rt->kind == CAPN_DYN_STRUCT && rt->st != NULL;
}

/* 0 acyclic, 1 reaches parent, 2 internal cycle.
 * Tag 1 is on the stack, 2 finished acyclic, 3 finished cyclic,
 * 4 reached the parent. Tag 4 stays for the rest of the encode, so
 * each struct is walked once.
 * The first struct stays in flat_one. A second struct allocates the table. */
static int flat_promote(struct capn_jstate *js)
{
	struct oa_res got;

	if (js->flat.kind == 0)
		oa_bind(&js->flat, 0);
	js->flat.kind = OA_FLAT;
	got = oa_enter(&js->flat, js->flat_one, js->flat_tag, 0);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	js->flat_one = NULL;
	js->flat_tag = 0;
	return 0;
}

static int flat_recall(struct capn_jstate *js, const struct capn_dyn_struct *s,
                       int *prev)
{
	struct oa_res got;

	*prev = 0;
	if (js->flat.cap == 0) {
		if (js->flat_one == NULL) {
			js->flat_one = s;
			js->flat_tag = 1;
			return 0;
		}
		if (js->flat_one == s) {
			*prev = js->flat_tag & 7;
			if (*prev == 0)
				js->flat_tag = (js->flat_tag & ~7) | 1;
			return 0;
		}
		if (flat_promote(js) != 0)
			return -1;
	}
	got = oa_enter(&js->flat, s, 1, 0);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	*prev = got.prev & 7;
	if (*prev == 0)
		js->flat.tag[got.slot] =
			(unsigned char) ((js->flat.tag[got.slot] & ~7) | 1);
	return 0;
}

static int flat_paint(struct capn_jstate *js, const struct capn_dyn_struct *s, int tag)
{
	struct oa_res got;

	if (js->flat.cap == 0) {
		if (js->flat_one == s) {
			js->flat_tag = (js->flat_tag & ~7) | (tag & 7);
			return 0;
		}
		js->oom = 1;
		return -1;
	}
	got = oa_enter(&js->flat, s, 1, 0);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	js->flat.tag[got.slot] =
		(unsigned char) ((js->flat.tag[got.slot] & ~7) | (tag & 7));
	return 0;
}

/* 1 when this struct's name-clash result is already in the memo. */
static int clash_recall(struct capn_jstate *js, const struct capn_dyn_struct *s,
                        int *rc, int *joins)
{
	struct oa_hit h;
	int tag;

	if (js == NULL || s == NULL || js->flat.cap == 0) {
		if (js != NULL && s != NULL && js->flat_one == s &&
		    (js->flat_tag & 0x10) != 0) {
			*rc = (js->flat_tag & 0x20) != 0;
			if (joins != NULL)
				*joins = (js->flat_tag & 0x40) != 0;
			return 1;
		}
		return 0;
	}
	h = oa_probe(&js->flat, s, 0);
	if (!h.found || (js->flat.tag[h.slot] & 0x10) == 0)
		return 0;
	tag = js->flat.tag[h.slot];
	*rc = (tag & 0x20) != 0;
	if (joins != NULL)
		*joins = (tag & 0x40) != 0;
	return 1;
}

/* Store a 0 or 1 clash result on the struct pointer. -1 on allocation failure.
 * joins is the flatten bit from the same visit. */
static int clash_put(struct capn_jstate *js, const struct capn_dyn_struct *s,
                     int rc, int joins)
{
	unsigned char bit;
	struct oa_res got;

	if (rc < 0 || js == NULL || s == NULL)
		return rc;
	bit = (unsigned char) (0x10 | (rc ? 0x20 : 0) | (joins ? 0x40 : 0));
	if (js->flat.cap == 0) {
		if (js->flat_one == NULL || js->flat_one == s) {
			js->flat_one = s;
			js->flat_tag = (js->flat_tag & 7) | bit;
			return rc;
		}
		if (flat_promote(js) != 0)
			return -1;
	}
	got = oa_enter(&js->flat, s, bit, 0);
	if (got.slot < 0) {
		js->oom = 1;
		return -1;
	}
	if (got.prev != 0)
		js->flat.tag[got.slot] =
			(unsigned char) (js->flat.tag[got.slot] | bit);
	return rc;
}

static int flatten_walk(struct capn_jstate *js, const struct capn_dyn_struct *s,
                        const struct capn_schema_link *up,
                        const struct capn_dyn_struct *parent)
{
	int i, prev = 0, internal = 0, reach = 0, drop = 0;
	struct capn_schema_link here;

	if (s == NULL)
		return 0;
	if (s == parent)
		return 1;
	/* The previous frame is this type: a self-typed edge.
	 * Any earlier frame is a longer cycle. That cycle drops
	 * the document inside this walk. */
	if (schema_on(up, s)) {
		if (up != NULL && up->s == s)
			return 2;
		if (js != NULL)
			js->bad = 1;
		return 3;
	}
	if (flat_recall(js, s, &prev) != 0)
		return 2;
	if (prev == 2)
		return 0;
	if (prev == 5) {
		if (js != NULL)
			js->bad = 1;
		return 3;
	}
	if (prev == 4)
		return 1;
	if (prev == 3 || prev == 1)
		return 2;
	here.s = s;
	here.up = up;
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_type *t = &s->fields[i].type;
		int r;

		if (!capn_json_flatten_ok(&s->fields[i], t))
			continue;
		r = flatten_walk(js, t->st, &here, parent);
		if (r == 3)
			drop = 1;
		else if (r == 1) {
			reach = 1;
			if (js != NULL)
				js->bad = 1;
		} else if (r >= 2)
			internal = 1;
	}
	if (drop) {
		if (flat_paint(js, s, 5) != 0)
			return 3;
		return 3;
	}
	if (internal) {
		if (flat_paint(js, s, 3) != 0)
			return 2;
		return 2;
	}
	if (reach) {
		if (flat_paint(js, s, 4) != 0)
			return 2;
		return 1;
	}
	if (flat_paint(js, s, 2) != 0)
		return 2;
	return 0;
}

/* 0 none.
 * 1 a flatten edge reaches the parent through another type, any length.
 * 2 a self-typed flatten, or a self-edge that stays off this parent.
 * 3 a cycle that reaches a type already on the flatten path and is
 *   not that self-edge.
 * The walk returns 1 when the target type is the parent. That self
 * edge stays 2 so the caller can keep duplicate keys. Codes 1 and 3
 * set bad inside this walk. The caller does not raise dup_ok. */
static int flatten_cycles(struct capn_jstate *js, const struct capn_dyn_struct *target,
                         const struct capn_dyn_struct *parent)
{
	struct capn_schema_link here;
	int r;

	if (js == NULL || target == NULL || parent == NULL)
		return 0;
	here.s = parent;
	here.up = NULL;
	r = flatten_walk(js, target, &here, parent);
	if (js->oom)
		return 0;
	if (r == 1 && target == parent)
		return 2;
	if (r == 3)
		return 3;
	if (r == 1)
		return 1;
	return r > 0 ? 2 : 0;
}

/* 1 when a flattened group reaches its parent or contains a cycle.
 * The caller writes no document. decode_err becomes 1. */
static int group_flat_blocked(struct capn_jstate *js, const struct capn_dyn_struct *target,
                              const struct capn_dyn_struct *parent)
{
	if (!flatten_cycles(js, target, parent))
		return 0;
	if (js != NULL)
		js->bad = 1;
	return 1;
}

/* Workspace for one encode. It is a local of the encoder body.
 * The JSON bytes are a separate block that starts at 256 and doubles.
 * A struct path node lives in the field-walk frame that entered it.
 * The root frame is the one the spaced walk starts from. */
struct enc_ws {
	struct capn_jstate js;
	struct sb b;
	struct jctx j;
	struct frame anchor;
};

/* pretty selects the spaced form. Compact passes 0. */
static char *
capn_json_encode_body(const struct capn_dyn_struct *s, capn_ptr *st, int flags,
                      int pretty)
{
	struct enc_ws ws_store;
	struct enc_ws *ws;
	struct capn_jstate *state;
	struct capn *session;
	char *out;
	int cycle = 0;

	if (s == NULL || st == NULL)
		return NULL;

	session = (st->seg != NULL) ? st->seg->capn : NULL;
	/* A builder leaves nesting_valid clear.
	 * A chain past the session nesting limit keeps the closed prefix.
	 * decode_err is 1 on that prefix.
	 * A back edge on the live path returns no document.
	 * A pointer past the nesting stop is left unread.
	 * A shared child off the current path stays in the document.
	 * Each field-walk frame keeps one path node.
	 * The JSON bytes are a separate block. */
	memset(&ws_store, 0, sizeof ws_store);
	ws = &ws_store;
	state = &ws->js;
	state->plain = (flags & CAPN_DYN_PLAIN) != 0;
	state->key_ext = pretty;
	state->doc = &ws->b;
	state->keys.doc = pretty ? NULL : &ws->b;
	state->cycle = &cycle;
	/* The walk stack names the structs entered on this walk.
	 * A lookup reads the path set.
	 * A shared child off the current path stays in the document. */
	ws->b.own = state;
	ws->j.b = &ws->b;
	ws->j.js = state;
	ws->j.colon = ":";
	ws->j.comma = ",";
	/* A builder keeps the session nesting limit on this pass.
	 * A compact pass charges the reads a base encode charges.
	 * capn_dyn_to_json writes a longer builder document afterward. */
	if (pretty) {
		struct piece p;
		int multi = 0;

		p = json_pretty_struct(s, *st, &ws->anchor, 0, &multi, 0, NULL,
		                       NULL, state);
		if (p.s == NULL && p.n != 0)
			state->oom = 1;
		/* A hard read drops the document. A traversal stop keeps the
		 * bytes the walk already wrote when the field list still matches.
		 * A mismatch frees the piece inside the walker and returns none. */
		if (p.s != NULL && (capn_json_failed(state) || state->stop == 2)) {
			free(p.s);
			p.s = NULL;
		}
		out = p.s;
	} else {
		capn_json_struct(&ws->j, s, st, NULL, NULL, NULL);
		if (ws->b.err || capn_json_failed(state) || state->stop == 2) {
			free(ws->b.buf);
			out = NULL;
		} else {
			out = ws->b.buf ? ws->b.buf : empty_string();
			if (out == NULL)
				state->oom = 1;
		}
		if (ws->b.err > 1)
			state->oom = 1;
	}
	if (cycle || capn_json_failed(state) || state->stop == 2 ||
	    state->union_cut) {
		free(out);
		out = NULL;
	}
	if (out == NULL && session != NULL)
		session->decode_err = 1;
	oa_free(&state->names);
	oa_free(&state->keys);
	oa_free(&state->flat);
	path_clear(state);
	return out;
}

CAPN_EXPORT char *capn_dyn_to_json(const struct capn_dyn_struct *s, capn_ptr st,
                                   int flags)
{
	int pretty = (flags & CAPN_DYN_COMPACT) == 0;

	return capn_json_encode_body(s, &st, flags, pretty);
}

/* --- decoding ------------------------------------------------------------
 *
 * JSON and text are written into the segment as they are parsed. A list
 * is counted and allocated, then each element is written before the next
 * one is read. A struct field is stored when its value ends. Scalar
 * spellings still pass through the same leaf checks as before.
 */

enum { V_NULL, V_BOOL, V_NUM, V_STR, V_IDENT, V_LIST, V_OBJ };


struct vnode {
	int kind;
	int off;
	int blob;
	char *s;
	size_t n;
	struct vnode **v;
	char **k;
	int count, cap;
};

struct pctx {
	const char *p;
	size_t len, pos;
	struct capn_dyn_error *err;
	int failed;
	int depth;
};

static int append_utf8(char *out, size_t *n, unsigned long cp)
{
	if (cp < 0x80) {
		out[(*n)++] = (char) cp;
	} else if (cp < 0x800) {
		out[(*n)++] = (char) (0xc0 | (cp >> 6));
		out[(*n)++] = (char) (0x80 | (cp & 0x3f));
	} else if (cp < 0x10000) {
		out[(*n)++] = (char) (0xe0 | (cp >> 12));
		out[(*n)++] = (char) (0x80 | ((cp >> 6) & 0x3f));
		out[(*n)++] = (char) (0x80 | (cp & 0x3f));
	} else {
		out[(*n)++] = (char) (0xf0 | (cp >> 18));
		out[(*n)++] = (char) (0x80 | ((cp >> 12) & 0x3f));
		out[(*n)++] = (char) (0x80 | ((cp >> 6) & 0x3f));
		out[(*n)++] = (char) (0x80 | (cp & 0x3f));
	}
	return 0;
}

static int hexval(int ch)
{
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static void skip_ws(struct pctx *c, int allow_comments)
{
	while (c->pos < c->len) {
		char ch = c->p[c->pos];
		if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
			c->pos++;
		} else if (allow_comments && ch == '#') {
			while (c->pos < c->len && c->p[c->pos] != '\n')
				c->pos++;
		} else {
			break;
		}
	}
}


#define MAX_DEPTH 64

static int is_ident_char(int ch)
{
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
	       (ch >= '0' && ch <= '9') || ch == '_';
}

/* A C++ number ends before a letter, '_' or '.'. Digits are a valid end. */
static int num_boundary(int ch)
{
	if (ch < 0)
		return 1;
	if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '.')
		return 0;
	return 1;
}

/* Schema integer: 0x + hex, a leading 0 + octal digits, or a decimal.
 * The octal form wins on a short match, so 08 and 08.5 stop after the 0. */
static int match_integer(const char *p, size_t len, size_t pos, size_t *end)
{
	size_t j;
	int next;

	if (pos >= len || p[pos] < '0' || p[pos] > '9')
		return 0;
	if (p[pos] == '0' && pos + 1 < len && p[pos + 1] == 'x') {
		j = pos + 2;
		if (j >= len || hexval((unsigned char) p[j]) < 0)
			return 0;
		while (j < len && hexval((unsigned char) p[j]) >= 0)
			j++;
		next = j < len ? (unsigned char) p[j] : -1;
		if (!num_boundary(next))
			return 0;
		*end = j;
		return 1;
	}
	if (p[pos] == '0') {
		j = pos + 1;
		while (j < len && p[j] >= '0' && p[j] <= '7')
			j++;
		next = j < len ? (unsigned char) p[j] : -1;
		if (!num_boundary(next))
			return 0;
		*end = j;
		return 1;
	}
	j = pos + 1;
	while (j < len && p[j] >= '0' && p[j] <= '9')
		j++;
	next = j < len ? (unsigned char) p[j] : -1;
	if (!num_boundary(next))
		return 0;
	*end = j;
	return 1;
}

/* Schema float. The exponent sign is part of the token after a leading 0. */
static int match_float(const char *p, size_t len, size_t pos, size_t *end)
{
	size_t j = pos;
	int next;

	if (j >= len || p[j] < '0' || p[j] > '9')
		return 0;
	while (j < len && p[j] >= '0' && p[j] <= '9')
		j++;
	if (j < len && p[j] == '.') {
		j++;
		while (j < len && p[j] >= '0' && p[j] <= '9')
			j++;
	}
	if (j < len && (p[j] == 'e' || p[j] == 'E')) {
		j++;
		if (j < len && (p[j] == '+' || p[j] == '-'))
			j++;
		while (j < len && p[j] >= '0' && p[j] <= '9')
			j++;
	}
	next = j < len ? (unsigned char) p[j] : -1;
	if (!num_boundary(next))
		return 0;
	*end = j;
	return 1;
}

/* Text integer spelling, magnitude in uint64. Leading 0 is octal, 0x is hex.
 * A leading + is rejected. Returns 0 on a full match. */
static int text_int_mag(const char *s, int *neg, unsigned long long *mag)
{
	char *end;
	int base;

	*neg = 0;
	if (*s == '-') {
		*neg = 1;
		s++;
	}
	if (*s < '0' || *s > '9')
		return -1;
	if (s[0] == '0' && s[1] == 'x')
		base = 16;
	else if (s[0] == '0' && s[1] == 'X')
		return -1;
	else if (s[0] == '0')
		base = 8;
	else
		base = 10;
	errno = 0;
	*mag = strtoull(s, &end, base);
	if (end == s || *end != '\0' || errno == ERANGE)
		return -1;
	return 0;
}

/* --- building a message from the tree ---------------------------------- */

struct bctx {
	struct capn_dyn_error *err;
	int failed;
	int json;
	/* Discriminant addresses whose JSON tag was present. A valueName
	 * with no tag leaves that union unset. */
	char **seen;
	int nseen, capseen;
};

static int berr(struct bctx *b, const struct vnode *at, const char *fmt, ...)
{
	va_list ap;
	if (!b->failed) {
		b->failed = 1;
		if (b->err) {
			va_start(ap, fmt);
			vsnprintf(b->err->message, sizeof b->err->message, fmt, ap);
			va_end(ap);
			b->err->offset = at ? at->off : -1;
		}
	}
	return -1;
}

static int str_is(const struct vnode *n, const char *lit)
{
	return n->s != NULL && strcmp(n->s, lit) == 0;
}

/* Text integer tokens are numbers. A float also takes the names nan,
 * inf, and -inf. A quoted string and a binary literal fill neither.
 * A bare value and a named field share this check. */
static int text_number_token(int kind, const struct vnode *val)
{
	switch (kind) {
	case CAPN_DYN_INT8: case CAPN_DYN_INT16: case CAPN_DYN_INT32: case CAPN_DYN_INT64:
	case CAPN_DYN_UINT8: case CAPN_DYN_UINT16: case CAPN_DYN_UINT32: case CAPN_DYN_UINT64:
		return val->kind == V_NUM;
	case CAPN_DYN_FLOAT32: case CAPN_DYN_FLOAT64:
		return val->kind == V_NUM ||
		       (val->kind == V_IDENT &&
		        (str_is(val, "nan") || str_is(val, "inf") || str_is(val, "-inf")));
	default:
		return 0;
	}
}

/* A JSON number is a double, then checked the way dynamic.c++ checks a
 * float-to-integer conversion: in range of the widened min and max, and
 * equal to that integer when read back as a double. */
static int json_number_as_int(struct bctx *b, const struct vnode *n, int kind,
                              uint64_t *bits)
{
	static const int width[] = {0, 0, 8, 16, 32, 64, 8, 16, 32, 64};
	int w = width[kind];
	int sgn = is_signed(kind);
	char *end;
	double d, minv, maxv;

	d = strtod(n->s, &end);
	if (end == n->s || *end != '\0')
		return berr(b, n, "expected an integer");
	if (sgn) {
		int64_t result;
		switch (w) {
		case 8: minv = (double) INT8_MIN; maxv = (double) INT8_MAX; break;
		case 16: minv = (double) INT16_MIN; maxv = (double) INT16_MAX; break;
		case 32: minv = (double) INT32_MIN; maxv = (double) INT32_MAX; break;
		default: minv = (double) INT64_MIN; maxv = (double) INT64_MAX; break;
		}
		/* (double)INT64_MAX is 2^63, so an inclusive compare lets that
		 * value through and the cast is out of range. */
		if (!(d >= minv) || !(w == 64 ? d < maxv : d <= maxv))
			return berr(b, n, "integer out of range");
		switch (w) {
		case 8: result = (int8_t) d; break;
		case 16: result = (int16_t) d; break;
		case 32: result = (int32_t) d; break;
		default: result = (int64_t) d; break;
		}
		if ((double) result != d)
			return berr(b, n, "integer out of range");
		*bits = (uint64_t) result;
	} else {
		uint64_t result;
		minv = 0;
		switch (w) {
		case 8: maxv = (double) UINT8_MAX; break;
		case 16: maxv = (double) UINT16_MAX; break;
		case 32: maxv = (double) UINT32_MAX; break;
		default: maxv = (double) UINT64_MAX; break;
		}
		/* (double)UINT64_MAX is 2^64, same hole as the signed bound. */
		if (!(d >= minv) || !(w == 64 ? d < maxv : d <= maxv))
			return berr(b, n, "integer out of range");
		switch (w) {
		case 8: result = (uint8_t) d; break;
		case 16: result = (uint16_t) d; break;
		case 32: result = (uint32_t) d; break;
		default: result = (uint64_t) d; break;
		}
		if ((double) result != d)
			return berr(b, n, "integer out of range");
		*bits = result;
	}
	if (w < 64)
		*bits &= (1ull << w) - 1;
	return 0;
}

static int parse_scalar(struct bctx *b, const struct capn_dyn_type *t,
                        const struct vnode *n, uint64_t *bits)
{
	int kind = t->kind;
	char *end;

	switch (kind) {
	case CAPN_DYN_BOOL:
		if (n->kind == V_BOOL || n->kind == V_IDENT) {
			if (str_is(n, "true")) { *bits = 1; return 0; }
			if (str_is(n, "false")) { *bits = 0; return 0; }
		}
		return berr(b, n, "expected true or false");
	case CAPN_DYN_INT8: case CAPN_DYN_INT16: case CAPN_DYN_INT32: case CAPN_DYN_INT64:
	case CAPN_DYN_UINT8: case CAPN_DYN_UINT16: case CAPN_DYN_UINT32: case CAPN_DYN_UINT64: {
		static const int width[] = {0, 0, 8, 16, 32, 64, 8, 16, 32, 64};
		int w = width[kind];
		int sgn = is_signed(kind);
		int neg;
		const char *s;
		unsigned long long mag;
		unsigned long long limit;

		if (!b->json && !text_number_token(kind, n))
			return berr(b, n, "expected an integer");
		if ((n->kind != V_NUM && n->kind != V_STR) || n->n == 0)
			return berr(b, n, "expected an integer");
		/* Text integers and JSON strings stay exact. A JSON number is a double. */
		if (b->json && n->kind == V_NUM)
			return json_number_as_int(b, n, kind, bits);
		s = n->s;
		if (!b->json && n->kind == V_NUM) {
			/* Text spelling: leading 0 is octal. Upper-case 0X fails. */
			if (text_int_mag(s, &neg, &mag) != 0)
				return berr(b, n, "integer out of range or malformed");
		} else {
			neg = (*s == '-');
			if (*s == '-' || *s == '+')
				s++;
			if (!(*s >= '0' && *s <= '9'))
				return berr(b, n, "expected an integer");
			errno = 0;
			mag = strtoull(s, &end, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10);
			if (*end != '\0' || errno == ERANGE)
				return berr(b, n, "integer out of range or malformed");
		}
		limit = sgn ? (1ull << (w - 1)) : (w == 64 ? ~0ull : (1ull << w) - 1);
		if (neg) {
			if (!sgn || mag > limit)
				return berr(b, n, "integer out of range");
			*bits = (uint64_t) (0 - mag);
		} else {
			if (sgn ? mag > limit - 1 : mag > limit)
				return berr(b, n, "integer out of range");
			*bits = mag;
		}
		if (w < 64)
			*bits &= (1ull << w) - 1;
		return 0;
	}
	case CAPN_DYN_FLOAT32:
	case CAPN_DYN_FLOAT64: {
		double d;
		if (!b->json && !text_number_token(kind, n))
			return berr(b, n, "expected a number");
		if (n->kind == V_NUM) {
			int fneg = 0;
			unsigned long long mag = 0;
			if (!b->json && text_int_mag(n->s, &fneg, &mag) == 0) {
				/* An integer token converts as that integer, so 010 is 8. */
				if (fneg && mag > (unsigned long long) INT64_MAX + 1ull)
					return berr(b, n, "expected a number");
				if (fneg && mag != 0)
					d = -(double) mag;
				else
					d = (double) mag;
			} else if (!b->json && n->s[0] == '+') {
				return berr(b, n, "expected a number");
			} else {
				errno = 0;
				d = strtod(n->s, &end);
				if (*end != '\0')
					return berr(b, n, "expected a number");
			}
		} else if (n->kind == V_STR || n->kind == V_IDENT) {
			if (!b->json && n->kind == V_IDENT) {
				if (str_is(n, "nan")) d = NAN;
				else if (str_is(n, "inf")) d = INFINITY;
				else if (str_is(n, "-inf")) d = -INFINITY;
				else return berr(b, n, "expected a number");
			} else if (str_is(n, "NaN") || str_is(n, "nan")) d = NAN;
			else if (str_is(n, "Infinity") || str_is(n, "inf")) d = INFINITY;
			else if (str_is(n, "-Infinity") || str_is(n, "-inf")) d = -INFINITY;
			else return berr(b, n, "expected a number");
		} else {
			return berr(b, n, "expected a number");
		}
		if (kind == CAPN_DYN_FLOAT32)
			*bits = capn_from_f32((float) d);
		else
			*bits = capn_from_f64(d);
		return 0;
	}
	case CAPN_DYN_ENUM: {
		int i;
		if (enum_bad(t->en))
			return berr(b, n, "malformed enum descriptor");
		if (!b->json && n->kind != V_IDENT)
			return berr(b, n, "expected an enumerant name");
		if ((n->kind == V_STR || n->kind == V_IDENT) && t->en != NULL) {
			for (i = 0; i < enum_count(t->en); i++) {
				const char *jn = t->en->json_names != NULL ? t->en->json_names[i] : NULL;
				/* JSON keeps only $Json.name. Text still accepts both spellings. */
				if (b->json && jn != NULL) {
					if (strcmp(jn, n->s) == 0) {
						*bits = (uint64_t) i;
						return 0;
					}
					continue;
				}
				if (t->en->names[i] != NULL && strcmp(t->en->names[i], n->s) == 0) {
					*bits = (uint64_t) i;
					return 0;
				}
				if (jn != NULL && strcmp(jn, n->s) == 0) {
					*bits = (uint64_t) i;
					return 0;
				}
			}
			return berr(b, n, "no such enumerant: %s", n->s);
		}
		if (b->json && n->kind == V_NUM) {
			unsigned long v = strtoul(n->s, &end, 10);
			if (*end == '\0' && v < 65536) {
				*bits = v;
				return 0;
			}
		}
		return berr(b, n, "expected an enumerant name");
	}
	default:
		return berr(b, n, "not a scalar");
	}
}

static int fill_struct(struct bctx *b, const struct capn_dyn_struct *s,
                       const struct frame *fr, capn_ptr st, const struct vnode *obj,
                       int nested);

static int build_data(struct bctx *b, struct capn_segment *seg, const struct vnode *n, capn_ptr *out)
{
	capn_list8 l;
	int i;

	if (n->kind == V_STR) {
		/* Text spells Data as a string or 0x"...". JSON accepts a string
		 * only through $Json.base64 and $Json.hex, which never reach here. */
		if (b->json)
			return berr(b, n, "expected data");
		if (n->n > 0x1fffffffu)
			return berr(b, n, "data too long");
		l = capn_new_list8(seg, (int) n->n);
		if (l.p.type == CAPN_NULL)
			return berr(b, n, "out of memory");
		if (n->n)
			capn_setv8(l, 0, (const uint8_t *) n->s, (int) n->n);
		*out = l.p;
		return 0;
	}
	if (n->kind == V_LIST) {
		/* JSON data is a byte list. Text data is a string or 0x"...". */
		if (!b->json)
			return berr(b, n, "expected data");
		l = capn_new_list8(seg, n->count);
		if (l.p.type == CAPN_NULL)
			return berr(b, n, "out of memory");
		for (i = 0; i < n->count; i++) {
			uint64_t v = 0;
			struct capn_dyn_type t = {CAPN_DYN_UINT8, NULL, NULL, NULL, NULL, 0, 0};
			if (parse_scalar(b, &t, n->v[i], &v) != 0)
				return -1;
			capn_set8(l, i, (uint8_t) v);
		}
		*out = l.p;
		return 0;
	}
	return berr(b, n, "expected data");
}

static int set_text_at(struct bctx *b, capn_ptr container, int off, const struct vnode *n)
{
	capn_text t;
	if (n->kind != V_STR || n->blob)
		return berr(b, n, "expected text");
	if (n->n > (size_t) INT_MAX)
		return berr(b, n, "text too long");
	t.str = n->s;
	t.len = (int) n->n;
	t.seg = NULL;
	if (capn_set_text(container, off, t) != 0)
		return berr(b, n, "could not store text");
	return 0;
}

static int build_list(struct bctx *b, struct capn_segment *seg, const struct capn_dyn_type *lt,
                      const struct frame *fr, const struct vnode *n, capn_ptr *out)
{
	const struct frame *efr = fr;
	const struct capn_dyn_type *et = resolve(lt->elem, &efr);
	int i, cnt = n->count;
	capn_ptr list;

	if (n->kind != V_LIST)
		return berr(b, n, "expected a list");

	switch (et->kind) {
	case CAPN_DYN_VOID:
		list = capn_new_list(seg, cnt, 0, 0);
		break;
	case CAPN_DYN_BOOL: {
		capn_list1 l = capn_new_list1(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT8: case CAPN_DYN_UINT8: {
		capn_list8 l = capn_new_list8(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT16: case CAPN_DYN_UINT16: case CAPN_DYN_ENUM: {
		capn_list16 l = capn_new_list16(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT32: case CAPN_DYN_UINT32: case CAPN_DYN_FLOAT32: {
		capn_list32 l = capn_new_list32(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT64: case CAPN_DYN_UINT64: case CAPN_DYN_FLOAT64: {
		capn_list64 l = capn_new_list64(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_STRUCT:
		if (et->st == NULL)
			return berr(b, n, "list of a type without a descriptor");
		list = capn_new_struct_list(seg, cnt, et->st->data_words * 8, et->st->pointers);
		break;
	case CAPN_DYN_TEXT: case CAPN_DYN_DATA: case CAPN_DYN_LIST:
		list = capn_new_ptr_list(seg, cnt);
		break;
	default:
		return berr(b, n, "cannot build a list of this type");
	}
	if (list.type == CAPN_NULL)
		return berr(b, n, "could not allocate the list");
	if (b->json && cnt > 0 && jtype_dup(et))
		return berr(b, NULL, "duplicate JSON key");

	for (i = 0; i < cnt; i++) {
		const struct vnode *el = n->v[i];
		uint64_t bits = 0;
		switch (et->kind) {
		case CAPN_DYN_VOID:
			break;
		case CAPN_DYN_BOOL: {
			capn_list1 l;
			l.p = list;
			if (parse_scalar(b, et, el, &bits) != 0)
				return -1;
			capn_set1(l, i, (int) bits);
			break;
		}
		case CAPN_DYN_INT8: case CAPN_DYN_UINT8: {
			capn_list8 l;
			l.p = list;
			if (parse_scalar(b, et, el, &bits) != 0)
				return -1;
			capn_set8(l, i, (uint8_t) bits);
			break;
		}
		case CAPN_DYN_INT16: case CAPN_DYN_UINT16: case CAPN_DYN_ENUM: {
			capn_list16 l;
			l.p = list;
			if (parse_scalar(b, et, el, &bits) != 0)
				return -1;
			capn_set16(l, i, (uint16_t) bits);
			break;
		}
		case CAPN_DYN_INT32: case CAPN_DYN_UINT32: case CAPN_DYN_FLOAT32: {
			capn_list32 l;
			l.p = list;
			if (parse_scalar(b, et, el, &bits) != 0)
				return -1;
			capn_set32(l, i, (uint32_t) bits);
			break;
		}
		case CAPN_DYN_INT64: case CAPN_DYN_UINT64: case CAPN_DYN_FLOAT64: {
			capn_list64 l;
			l.p = list;
			if (parse_scalar(b, et, el, &bits) != 0)
				return -1;
			capn_set64(l, i, bits);
			break;
		}
		case CAPN_DYN_TEXT:
			if (set_text_at(b, list, i, el) != 0)
				return -1;
			break;
		case CAPN_DYN_DATA: {
			capn_ptr d;
			if (build_data(b, seg, el, &d) != 0)
				return -1;
			capn_setp(list, i, d);
			break;
		}
		case CAPN_DYN_LIST: {
			capn_ptr sub;
			if (build_list(b, seg, et, efr, el, &sub) != 0)
				return -1;
			capn_setp(list, i, sub);
			break;
		}
		case CAPN_DYN_STRUCT: {
			struct frame nf;
			capn_ptr elt = capn_getp(list, i, 0);
			enter_struct(&nf, et, efr);
			if (fill_struct(b, et->st, &nf, elt, el, 1) != 0)
				return -1;
			break;
		}
		}
	}
	*out = list;
	return 0;
}

/* kj::base64_decode_value. -1 is whitespace, -2 is padding, -3 is anything else. */
static int b64_value(unsigned char c)
{
	static const signed char decoding[256] = {
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-1,-1,-3,-1,-1,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-1,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,62,-3,-3,-3,63,
		52,53,54,55,56,57,58,59,  60,61,-3,-3,-3,-2,-3,-3,
		-3, 0, 1, 2, 3, 4, 5, 6,   7, 8, 9,10,11,12,13,14,
		15,16,17,18,19,20,21,22,  23,24,25,-3,-3,-3,-3,-3,
		-3,26,27,28,29,30,31,32,  33,34,35,36,37,38,39,40,
		41,42,43,44,45,46,47,48,  49,50,51,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
		-3,-3,-3,-3,-3,-3,-3,-3,  -3,-3,-3,-3,-3,-3,-3,-3,
	};
	return decoding[c];
}

/* kj::decodeBase64 (Cap'n Proto 1.4.0). Non-alphabet bytes are skipped.
 * A trailing partial quantum is left unwritten. The JSON handler stores
 * the bytes. A result past the list limit is rejected. */
static int decode_base64(const char *s, size_t n, uint8_t **out, int *outn)
{
	size_t max_out, i, o;
	uint8_t *buf;
	unsigned acc;
	int step;

	if (n > (SIZE_MAX - 7) / 6)
		return -1;
	max_out = (n * 6 + 7) / 8;
	buf = (uint8_t *) malloc(max_out > 0 ? max_out : 1);
	if (buf == NULL)
		return -1;
	acc = 0;
	step = 0;
	o = 0;
	for (i = 0; i < n; i++) {
		int fragment = b64_value((unsigned char) s[i]);
		if (fragment < 0)
			continue;
		switch (step) {
		case 0:
			acc = (unsigned) (fragment & 0x3f) << 2;
			step = 1;
			break;
		case 1:
			buf[o++] = (uint8_t) (acc | ((unsigned) (fragment & 0x30) >> 4));
			acc = (unsigned) (fragment & 0x0f) << 4;
			step = 2;
			break;
		case 2:
			buf[o++] = (uint8_t) (acc | ((unsigned) (fragment & 0x3c) >> 2));
			acc = (unsigned) (fragment & 0x03) << 6;
			step = 3;
			break;
		default:
			buf[o++] = (uint8_t) (acc | (unsigned) (fragment & 0x3f));
			step = 0;
			break;
		}
	}
	if (o > 0x1fffffffu || o > (size_t) INT_MAX) {
		free(buf);
		return -1;
	}
	*out = buf;
	*outn = (int) o;
	return 0;
}

static int hex_digit(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* kj::decodeHex (Cap'n Proto 1.4.0). An odd trailing nibble is dropped.
 * A non-hex nibble contributes zero. The JSON handler stores the bytes. */
static int decode_hex(const char *s, size_t n, uint8_t **out, int *outn)
{
	size_t i, o = n / 2;
	uint8_t *buf;
	if (o > 0x1fffffffu || o > (size_t) INT_MAX)
		return -1;
	buf = (uint8_t *) malloc(o > 0 ? o : 1);
	if (buf == NULL)
		return -1;
	for (i = 0; i < o; i++) {
		int hi = hex_digit(s[i * 2]);
		int lo = hex_digit(s[i * 2 + 1]);
		unsigned b = 0;
		if (hi >= 0)
			b = (unsigned) hi << 4;
		if (lo >= 0)
			b |= (unsigned) lo;
		buf[i] = (uint8_t) b;
	}
	*out = buf;
	*outn = (int) o;
	return 0;
}

static int assign_field(struct bctx *b, const struct capn_dyn_struct *s, const struct frame *fr,
                        capn_ptr st, const struct capn_dyn_field *f,
                        const struct capn_dyn_type *rt, const struct frame *ffr,
                        const struct vnode *val)
{
	uint64_t bits = 0;

	switch (rt->kind) {
	case CAPN_DYN_VOID:
		return 0;
	case CAPN_DYN_TEXT:
		if (val->kind == V_NULL) {
			if (b->json)
				return berr(b, val, "expected text");
			return 0;
		}
		return set_text_at(b, st, (int) f->offset, val);
	case CAPN_DYN_DATA: {
		capn_ptr d;
		if (val->kind == V_NULL) {
			if (b->json)
				return berr(b, val, "expected data");
			return 0;
		}
		if (b->json && f->json_data != 0) {
			uint8_t *raw = NULL;
			int rn = 0;
			capn_list8 l;
			if (val->kind != V_STR)
				return berr(b, val, "expected a string for %s", f->name);
			if (f->json_data == 1) {
				if (decode_base64(val->s, val->n, &raw, &rn) != 0)
					return berr(b, val, "invalid base64");
			} else if (decode_hex(val->s, val->n, &raw, &rn) != 0) {
				return berr(b, val, "invalid hex");
			}
			l = capn_new_list8(st.seg, rn);
			if (l.p.type == CAPN_NULL) {
				free(raw);
				return berr(b, val, "out of memory");
			}
			if (rn)
				capn_setv8(l, 0, raw, rn);
			free(raw);
			d = l.p;
		} else if (build_data(b, st.seg, val, &d) != 0) {
			return -1;
		}
		return capn_setp(st, (int) f->offset, d) ? berr(b, val, "could not store data") : 0;
	}
	case CAPN_DYN_LIST: {
		capn_ptr l;
		if (val->kind == V_NULL) {
			if (b->json)
				return berr(b, val, "expected a list");
			return 0;
		}
		if (build_list(b, st.seg, rt, ffr, val, &l) != 0)
			return -1;
		return capn_setp(st, (int) f->offset, l) ? berr(b, val, "could not store list") : 0;
	}
		case CAPN_DYN_STRUCT: {
			struct frame nf;
			capn_ptr sub;
			if (val->kind == V_NULL) {
				if (b->json)
					return berr(b, val, "expected an object");
				return 0;
			}
		if (rt->st == NULL)
			return berr(b, val, "field %s has no descriptor", f->name);
		sub = capn_new_struct(st.seg, rt->st->data_words * 8, rt->st->pointers);
		if (sub.type == CAPN_NULL)
			return berr(b, val, "could not allocate the struct");
		enter_struct(&nf, rt, ffr);
		if (fill_struct(b, rt->st, &nf, sub, val, 1) != 0)
			return -1;
		return capn_setp(st, (int) f->offset, sub) ? berr(b, val, "could not store struct") : 0;
	}
	case CAPN_DYN_INTERFACE:
	case CAPN_DYN_ANYPOINTER:
	case CAPN_DYN_PARAM:
		return berr(b, val, "field %s cannot be set from text or JSON", f->name);
	default:
		if (b->json && jparam_dup(f, rt))
			return berr(b, NULL, "duplicate JSON key");
		if (parse_scalar(b, rt, val, &bits) != 0)
			return -1;
		(void) fr;
		return capn_dyn_set_bits(st, f, bits) ? berr(b, val, "field %s does not fit the struct", f->name) : 0;
	}
}

enum { J_FIELD = 0, J_TAG = 1, J_VALUE = 2 };

struct jstep {
	const struct capn_dyn_struct *owner;
	const struct capn_dyn_field *f;
};

struct jhit {
	struct jstep step[8];
	int n;
	int kind;
};

static int jfind(const struct capn_dyn_struct *s, const struct frame *fr,
                 const char *key, struct jhit *h, int depth)
{
	int i;
	if (s == NULL || depth > 8)
		return 0;
	if (s->json_has_disc && s->json_disc_name != NULL &&
	    strcmp(key, s->json_disc_name) == 0) {
		h->kind = J_TAG;
		return 1;
	}
	if (s->json_has_disc && s->json_disc_value != NULL &&
	    strcmp(key, s->json_disc_value) == 0) {
		h->kind = J_VALUE;
		return 1;
	}
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		if (!json_is_key(s, f))
			continue;
		if (strcmp(json_key(f), key) == 0) {
			if (h->n >= 8)
				return 0;
			h->step[h->n].owner = s;
			h->step[h->n].f = f;
			h->n++;
			h->kind = J_FIELD;
			return 1;
		}
	}
	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		const struct frame *ffr = fr;
		const struct capn_dyn_type *rt = resolve(&f->type, &ffr);
		const char *pre, *rest;
		size_t np;
		int saved;
		if (!capn_json_flatten_ok(f, rt))
			continue;
		pre = f->json_prefix != NULL ? f->json_prefix : "";
		np = strlen(pre);
		if (np != 0 && strncmp(key, pre, np) != 0)
			continue;
		rest = key + np;
		if (h->n >= 8)
			return 0;
		h->step[h->n].owner = s;
		h->step[h->n].f = f;
		h->n++;
		saved = h->n;
		{
			struct frame nf;
			const struct frame *child_fr;
			if (f->is_group) {
				child_fr = fr;
			} else {
				enter_struct(&nf, rt, ffr);
				child_fr = &nf;
			}
			if (jfind(rt->st, child_fr, rest, h, depth + 1))
				return 1;
		}
		h->n = saved - 1;
	}
	return 0;
}

static char *union_disc_ptr(capn_ptr st, const struct capn_dyn_struct *s);
static int union_seen_has(struct bctx *b, char *disc);

/* Walk flattened containers. *curs is the struct the remaining key
 * belongs to. Returns 1 when a union member on the path has not been
 * tagged yet. That member stays unallocated. Structs before it stay. */
static int jwalk(struct bctx *b, const struct vnode *at,
                 const struct capn_dyn_struct *s, const struct frame *fr, capn_ptr st,
                 const struct jhit *h, int ncont, struct frame *owned,
                 const struct capn_dyn_struct **curs, const struct frame **curf, capn_ptr *cur)
{
	int i;
	*curs = s;
	*curf = fr;
	*cur = st;
	for (i = 0; i < ncont; i++) {
		const struct jstep *step = &h->step[i];
		const struct frame *ffr = *curf;
		const struct capn_dyn_type *rt = resolve(&step->f->type, &ffr);
		if (step->f->discriminant != CAPN_DYN_NO_DISCRIMINANT) {
			if (!union_seen_has(b, union_disc_ptr(*cur, step->owner)))
				return 1;
			if (capn_dyn_set_which(step->owner, *cur, step->f) != 0)
				return berr(b, at, "cannot select %s", step->f->name);
		}
		if (step->f->is_group) {
			*curs = rt->st;
			continue;
		}
		if (rt->st == NULL)
			return berr(b, at, "field %s has no descriptor", step->f->name);
		{
			capn_ptr sub = wire_ptr(*cur, step->f);
			if (sub.type == CAPN_NULL) {
				sub = capn_new_struct((*cur).seg, rt->st->data_words * 8, rt->st->pointers);
				if (sub.type == CAPN_NULL)
					return berr(b, at, "could not allocate the struct");
				if (capn_setp(*cur, (int) step->f->offset, sub))
					return berr(b, at, "could not store struct");
			}
			enter_struct(&owned[i], rt, ffr);
			*cur = sub;
			*curs = rt->st;
			*curf = &owned[i];
		}
	}
	return 0;
}

static char *union_disc_ptr(capn_ptr st, const struct capn_dyn_struct *s)
{
	capn_resolve(&st);
	if (s == NULL || s->union_count == 0 || st.type != CAPN_STRUCT || st.data == NULL)
		return NULL;
	return st.data + 2 * (int) s->union_offset;
}

static int union_seen_has(struct bctx *b, char *disc)
{
	int i;
	if (disc == NULL)
		return 0;
	for (i = 0; i < b->nseen; i++)
		if (b->seen[i] == disc)
			return 1;
	return 0;
}

static int union_seen_add(struct bctx *b, char *disc)
{
	int i;
	char **nbuf;
	int cap;
	if (disc == NULL)
		return 0;
	for (i = 0; i < b->nseen; i++)
		if (b->seen[i] == disc)
			return 0;
	if (b->nseen == b->capseen) {
		cap = b->capseen ? b->capseen * 2 : 4;
		nbuf = (char **) realloc(b->seen, (size_t) cap * sizeof *nbuf);
		if (nbuf == NULL)
			return -1;
		b->seen = nbuf;
		b->capseen = cap;
	}
	b->seen[b->nseen++] = disc;
	return 0;
}

static int japply_leaf(struct bctx *b, const struct capn_dyn_struct *s, const struct frame *fr,
                       capn_ptr st, const struct capn_dyn_field *f, const struct vnode *val)
{
	const struct frame *ffr = fr;
	const struct capn_dyn_type *rt = resolve(&f->type, &ffr);
	if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
	    capn_dyn_set_which(s, st, f) != 0)
		return berr(b, val, "cannot select %s", f->name);
	if (f->is_group) {
		if (rt->st == NULL)
			return berr(b, val, "group %s has no descriptor", f->name);
		return fill_struct(b, rt->st, fr, st, val, 1);
	}
	return assign_field(b, s, fr, st, f, rt, ffr, val);
}

static int clear_slot(capn_ptr st, const struct capn_dyn_field *f);

/* Zero a group the way DynamicStruct::Builder::clear does: the union's
 * default member, then every field that is not in that union. */
static int clear_group(capn_ptr st, const struct capn_dyn_field *f)
{
	const struct capn_dyn_struct *g = f->type.st;
	const struct capn_dyn_field *zero = NULL;
	int i;

	if (g == NULL)
		return 0;
	if (g->union_count > 0) {
		for (i = 0; i < g->nfields; i++) {
			if (g->fields[i].discriminant == 0) {
				zero = &g->fields[i];
				break;
			}
		}
		if (zero != NULL) {
			if (capn_dyn_set_which(g, st, zero) != 0)
				return -1;
			if (clear_slot(st, zero) != 0)
				return -1;
		}
	}
	for (i = 0; i < g->nfields; i++) {
		if (g->fields[i].discriminant != CAPN_DYN_NO_DISCRIMINANT)
			continue;
		if (clear_slot(st, &g->fields[i]) != 0)
			return -1;
	}
	return 0;
}

/* Raw zero is the schema default. A pointer slot is eight zero bytes. */
static int clear_slot(capn_ptr st, const struct capn_dyn_field *f)
{
	if (f->is_group)
		return clear_group(st, f);
	switch (f->type.kind) {
	case CAPN_DYN_VOID:
		return 0;
	case CAPN_DYN_TEXT:
	case CAPN_DYN_DATA:
	case CAPN_DYN_LIST:
	case CAPN_DYN_STRUCT:
	case CAPN_DYN_INTERFACE:
	case CAPN_DYN_ANYPOINTER:
	case CAPN_DYN_PARAM:
		capn_resolve(&st);
		if (st.type != CAPN_STRUCT || st.data == NULL)
			return -1;
		if ((int) f->offset < 0 || (unsigned) f->offset >= st.ptrs)
			return -1;
		memset(st.data + st.datasz + 8 * (int) f->offset, 0, 8);
		return 0;
	default:
		return capn_dyn_set_bits(st, f, f->default_bits);
	}
}

static int japply(struct bctx *b, const struct capn_dyn_struct *s, const struct frame *fr,
                  capn_ptr st, const struct jhit *h, const struct vnode *val)
{
	const struct capn_dyn_struct *curs;
	const struct frame *curf;
	struct frame owned[8];
	capn_ptr cur;
	int ncont = h->n;
	int walked;

	if (h->kind == J_FIELD)
		ncont = h->n - 1;
	walked = jwalk(b, val, s, fr, st, h, ncont, owned, &curs, &curf, &cur);
	/* 1: a flattened union member is waiting for its tag. */
	if (walked > 0)
		return 1;
	if (walked != 0)
		return -1;
	if (h->kind == J_TAG) {
		int i;
		const struct capn_dyn_field *mem = NULL;
		if (val->kind != V_STR)
			return berr(b, val, "discriminator must be a string");
		for (i = 0; i < curs->nfields; i++) {
			if (curs->fields[i].discriminant != CAPN_DYN_NO_DISCRIMINANT &&
			    strcmp(json_key(&curs->fields[i]), val->s) == 0) {
				mem = &curs->fields[i];
				break;
			}
		}
		/* An unknown tag string is ignored and the union is left alone. */
		if (mem == NULL)
			return 0;
		/* clear() selects the member and drops a value already written. */
		if (capn_dyn_set_which(curs, cur, mem) != 0)
			return berr(b, val, "cannot select %s", mem->name);
		if (clear_slot(cur, mem) != 0)
			return berr(b, val, "cannot clear %s", mem->name);
		if (union_seen_add(b, union_disc_ptr(cur, curs)) != 0)
			return berr(b, val, "out of memory");
		return 0;
	}
	if (h->kind == J_VALUE) {
		const struct capn_dyn_field *mem;
		/* No tag yet. The object walk retries this key. */
		if (!union_seen_has(b, union_disc_ptr(cur, curs)))
			return 1;
		mem = active_union_field(curs, cur);
		if (mem == NULL)
			return berr(b, val, "union value without a selected member");
		return japply_leaf(b, curs, curf, cur, mem, val);
	}
	return japply_leaf(b, h->step[h->n - 1].owner, curf, cur, h->step[h->n - 1].f, val);
}

/* A bare value fills the struct's first field only when the token matches
 * that field. A string stays text and a binary literal stays data, so
 * neither fills an integer. The root value stays an object. JSON is
 * unchanged. */
static int fill_first_field(struct bctx *b, const struct capn_dyn_struct *s,
                            const struct frame *fr, capn_ptr st, const struct vnode *val)
{
	const struct capn_dyn_field *f;
	const struct frame *ffr;
	const struct capn_dyn_type *rt;

	if (s->nfields < 1)
		return berr(b, val, "expected an object for %s", s->name);
	f = &s->fields[0];
	if (f->is_group)
		return berr(b, val, "expected an object for %s", s->name);
	ffr = fr;
	rt = resolve(&f->type, &ffr);
	switch (rt->kind) {
	case CAPN_DYN_VOID:
		if (!(val->kind == V_IDENT && str_is(val, "void")))
			return berr(b, val, "expected an object for %s", s->name);
		break;
	case CAPN_DYN_BOOL:
		if (!(val->kind == V_IDENT &&
		      (str_is(val, "true") || str_is(val, "false"))))
			return berr(b, val, "expected an object for %s", s->name);
		break;
	case CAPN_DYN_INT8: case CAPN_DYN_INT16: case CAPN_DYN_INT32: case CAPN_DYN_INT64:
	case CAPN_DYN_UINT8: case CAPN_DYN_UINT16: case CAPN_DYN_UINT32: case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT32: case CAPN_DYN_FLOAT64:
		if (!text_number_token(rt->kind, val))
			return berr(b, val, "expected an object for %s", s->name);
		break;
	case CAPN_DYN_TEXT:
		if (val->kind != V_STR || val->blob)
			return berr(b, val, "expected an object for %s", s->name);
		break;
	default:
		return berr(b, val, "expected an object for %s", s->name);
	}
	if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
	    capn_dyn_set_which(s, st, f) != 0)
		return berr(b, val, "cannot select %s", f->name);
	return assign_field(b, s, fr, st, f, rt, ffr, val);
}

/* 0 applied or ignored, 1 retry after a tag, -1 error. */
static int json_apply_key(struct bctx *b, const struct capn_dyn_struct *s,
                          const struct frame *fr, capn_ptr st,
                          const struct vnode *obj, int index)
{
	struct jhit h;

	memset(&h, 0, sizeof h);
	if (!jfind(s, fr, obj->k[index], &h, 0))
		return 0;
	return japply(b, s, fr, st, &h, obj->v[index]);
}

static int fill_struct(struct bctx *b, const struct capn_dyn_struct *s,
                       const struct frame *fr, capn_ptr st, const struct vnode *obj,
                       int nested)
{
	int i;

	if (obj->kind != V_OBJ) {
		if (nested && !b->json)
			return fill_first_field(b, s, fr, st, obj);
		return berr(b, obj, "expected an object for %s", s->name);
	}
	if (!b->json) {
		for (i = 0; i < obj->count; i++) {
			const struct capn_dyn_field *f = capn_dyn_find_field(s, obj->k[i]);
			const struct frame *ffr = fr;
			const struct capn_dyn_type *rt;

			if (f == NULL)
				return berr(b, obj->v[i], "no field named %s in %s", obj->k[i], s->name);
			if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
			    capn_dyn_set_which(s, st, f) != 0)
				return berr(b, obj->v[i], "cannot select %s", f->name);
			rt = resolve(&f->type, &ffr);
			if (f->is_group) {
				if (rt->st == NULL)
					return berr(b, obj->v[i], "group %s has no descriptor", f->name);
				if (fill_struct(b, rt->st, fr, st, obj->v[i], 1) != 0)
					return -1;
			} else if (assign_field(b, s, fr, st, f, rt, ffr, obj->v[i]) != 0) {
				return -1;
			}
		}
		return 0;
	}
	if (b->json && s->json_dup)
		return berr(b, NULL, "duplicate JSON key");
	if (b->json) {
		int c = field_names_clash(NULL, NULL, s, NULL);

		if (c < 0)
			return berr(b, NULL, "out of memory");
		if (c > 0)
			return berr(b, NULL, "duplicate JSON key");
	}

	/* Keys stay in order. A tag clears its member, so a value written
	 * earlier in the object is wiped. A union value waits for its tag. */
	{
		int *defer = NULL;
		int nd = 0;
		int cap = 0;
		int j;

		for (i = 0; i < obj->count; i++) {
			int rc = json_apply_key(b, s, fr, st, obj, i);
			if (rc < 0) {
				free(defer);
				return -1;
			}
			if (rc > 0) {
				if (nd == cap) {
					int ncap = cap ? cap * 2 : 4;
					int *nbuf = (int *) realloc(defer, (size_t) ncap * sizeof *nbuf);
					if (nbuf == NULL) {
						free(defer);
						return berr(b, obj, "out of memory");
					}
					defer = nbuf;
					cap = ncap;
				}
				defer[nd++] = i;
			}
		}
		while (nd > 0) {
			int w = 0;
			for (j = 0; j < nd; j++) {
				int rc = json_apply_key(b, s, fr, st, obj, defer[j]);
				if (rc < 0) {
					free(defer);
					return -1;
				}
				if (rc > 0)
					defer[w++] = defer[j];
			}
			if (w == nd)
				break;
			nd = w;
		}
		free(defer);
	}
	return 0;
}

/* Decode writes each value into the segment. A list's length is fixed, so
 * the elements are counted with no allocation, the list is created, and
 * each element is stored before the next one is read. Union values that
 * arrive before their tag keep a byte span in the input, not a tree. */

struct sbuf {
	char *p;
	size_t n;
	size_t cap;
	char stk[128];
	int heap;
};

struct leaf {
	struct vnode v;
	struct sbuf buf;
};

struct jhold {
	char *key;
	size_t begin;
	size_t end;
};

static int berr_off(struct bctx *b, int off, const char *fmt, ...)
{
	va_list ap;

	if (b->failed)
		return -1;
	b->failed = 1;
	if (b->err) {
		va_start(ap, fmt);
		vsnprintf(b->err->message, sizeof b->err->message, fmt, ap);
		va_end(ap);
		b->err->offset = off;
	}
	return -1;
}

static int peek_ch(struct pctx *c, int comments, int *off)
{
	skip_ws(c, comments);
	if (off)
		*off = (int) c->pos;
	if (c->pos >= c->len)
		return -1;
	return (unsigned char) c->p[c->pos];
}

static void sbuf_init(struct sbuf *b)
{
	b->p = b->stk;
	b->n = 0;
	b->cap = sizeof b->stk;
	b->heap = 0;
	b->stk[0] = '\0';
}

static void sbuf_free(struct sbuf *b)
{
	if (b->heap)
		free(b->p);
	b->p = b->stk;
	b->n = 0;
	b->cap = sizeof b->stk;
	b->heap = 0;
}

static int sbuf_room(struct sbuf *b, size_t n)
{
	char *p;

	if (n <= b->cap)
		return 0;
	p = (char *) malloc(n);
	if (p == NULL)
		return -1;
	if (b->n)
		memcpy(p, b->p, b->n);
	if (b->heap)
		free(b->p);
	b->p = p;
	b->cap = n;
	b->heap = 1;
	return 0;
}

static int sbuf_copy(struct sbuf *b, const char *s, size_t n)
{
	if (sbuf_room(b, n + 1))
		return -1;
	if (n)
		memcpy(b->p, s, n);
	b->p[n] = '\0';
	b->n = n;
	return 0;
}

static char lit_empty[] = "";
static char lit_true[] = "true";
static char lit_false[] = "false";
static char lit_null[] = "null";

static void leaf_init(struct leaf *L)
{
	memset(L, 0, sizeof *L);
	sbuf_init(&L->buf);
	L->v.s = lit_empty;
}

static void leaf_bind(struct leaf *L)
{
	L->v.s = L->buf.p;
	L->v.n = L->buf.n;
}

static void leaf_free(struct leaf *L)
{
	sbuf_free(&L->buf);
}

static int put_byte(char *dest, size_t *o, int ch)
{
	if (dest)
		dest[*o] = (char) ch;
	(*o)++;
	return 0;
}

/* Quoted string. dest NULL counts decoded bytes. A non-NULL dest receives
 * those bytes and, when term is set, a trailing NUL. */
static int scan_string(struct pctx *c, int json, char *dest, size_t *nout, int term)
{
	int start = (int) c->pos;
	size_t o = 0;

	if (c->pos >= c->len || c->p[c->pos] != '"')
		return perr(c, start, "unterminated string");
	c->pos++;
	while (c->pos < c->len && c->p[c->pos] != '"') {
		unsigned char ch = (unsigned char) c->p[c->pos++];
		char tmp[4];
		size_t tn;
		unsigned long cp;
		int k;

		if (ch != '\\') {
			if (json && ch < 0x20)
				return perr(c, (int) c->pos - 1, "control character in string");
			put_byte(dest, &o, ch);
			continue;
		}
		if (c->pos >= c->len)
			break;
		ch = (unsigned char) c->p[c->pos++];
		switch (ch) {
		case '"': put_byte(dest, &o, '"'); break;
		case '\\': put_byte(dest, &o, '\\'); break;
		case 'b': put_byte(dest, &o, '\b'); break;
		case 'f': put_byte(dest, &o, '\f'); break;
		case 'n': put_byte(dest, &o, '\n'); break;
		case 'r': put_byte(dest, &o, '\r'); break;
		case 't': put_byte(dest, &o, '\t'); break;
		case '/':
			if (!json)
				goto bad;
			put_byte(dest, &o, '/');
			break;
		case '\'':
			if (json)
				goto bad;
			put_byte(dest, &o, '\'');
			break;
		case 'a':
			if (json)
				goto bad;
			put_byte(dest, &o, '\a');
			break;
		case 'v':
			if (json)
				goto bad;
			put_byte(dest, &o, '\v');
			break;
		case 'u':
			if (!json)
				goto bad;
			cp = 0;
			for (k = 0; k < 4; k++) {
				int hv = c->pos < c->len ? hexval(c->p[c->pos]) : -1;
				if (hv < 0)
					goto bad;
				cp = cp * 16 + (unsigned long) hv;
				c->pos++;
			}
			tn = 0;
			append_utf8(tmp, &tn, cp);
			if (dest)
				memcpy(dest + o, tmp, tn);
			o += tn;
			break;
		case 'x': {
			int hv, v = 0;
			if (json)
				goto bad;
			for (k = 0; k < 2 && c->pos < c->len && (hv = hexval(c->p[c->pos])) >= 0; k++) {
				v = v * 16 + hv;
				c->pos++;
			}
			if (k == 0)
				goto bad;
			put_byte(dest, &o, v);
			break;
		}
		default:
			if (!json && ch >= '0' && ch <= '7') {
				int v = ch - '0';
				for (k = 0; k < 2 && c->pos < c->len && c->p[c->pos] >= '0' && c->p[c->pos] <= '7'; k++)
					v = v * 8 + (c->p[c->pos++] - '0');
				put_byte(dest, &o, v);
				break;
			}
			goto bad;
		}
		continue;
	bad:
		return perr(c, (int) c->pos - 1, "bad escape in string");
	}
	if (c->pos >= c->len)
		return perr(c, start, "unterminated string");
	c->pos++;
	if (dest && term)
		dest[o] = '\0';
	if (nout)
		*nout = o;
	return 0;
}

static int scan_hex_blob(struct pctx *c, uint8_t *dest, size_t *nout)
{
	int start = (int) c->pos;
	size_t o = 0;

	if (!(c->pos + 2 < c->len && c->p[c->pos] == '0' &&
	      (c->p[c->pos + 1] == 'x' || c->p[c->pos + 1] == 'X') &&
	      c->p[c->pos + 2] == '"'))
		return perr(c, start, "bad hex data literal");
	c->pos += 3;
	while (c->pos < c->len && c->p[c->pos] != '"') {
		int hi, lo;
		if (c->p[c->pos] == ' ' || c->p[c->pos] == '\t' || c->p[c->pos] == '\n') {
			c->pos++;
			continue;
		}
		hi = hexval(c->p[c->pos]);
		lo = c->pos + 1 < c->len ? hexval(c->p[c->pos + 1]) : -1;
		if (hi < 0 || lo < 0)
			return perr(c, (int) c->pos, "bad hex data literal");
		if (dest)
			dest[o] = (uint8_t) (hi * 16 + lo);
		o++;
		c->pos += 2;
	}
	if (c->pos >= c->len)
		return perr(c, start, "unterminated data literal");
	c->pos++;
	if (nout)
		*nout = o;
	return 0;
}

static int json_scan_number(struct pctx *c)
{
	int start = (int) c->pos;
	const char *dig;

	while (c->pos < c->len && (strchr("+-.eE", c->p[c->pos]) ||
	       (c->p[c->pos] >= '0' && c->p[c->pos] <= '9')))
		c->pos++;
	dig = c->p + start;
	if (*dig == '-')
		dig++;
	if ((size_t) (dig - c->p) + 1 < c->pos && *dig == '0' &&
	    dig[1] >= '0' && dig[1] <= '9')
		return perr(c, (int) (dig - c->p), "unexpected character in JSON");
	return 0;
}

/* 0 is a number, 1 is an identifier. The slice is the input spelling. */
static int scan_text_word(struct pctx *c, int *kind, size_t *from, size_t *to)
{
	int start = (int) c->pos;
	char ch;
	size_t dig, end = 0;

	if (c->pos >= c->len)
		return perr(c, (int) c->pos, "unexpected end of input");
	ch = c->p[c->pos];
	if (ch == '-' || (ch >= '0' && ch <= '9')) {
		int letter;
		if (ch == '-') {
			letter = c->pos + 1 < c->len &&
			         (((c->p[c->pos + 1] >= 'a' && c->p[c->pos + 1] <= 'z') ||
			           (c->p[c->pos + 1] >= 'A' && c->p[c->pos + 1] <= 'Z') ||
			           c->p[c->pos + 1] == '_'));
			if (letter) {
				c->pos++;
				while (c->pos < c->len && is_ident_char(c->p[c->pos]))
					c->pos++;
				*kind = 1;
				*from = (size_t) start;
				*to = c->pos;
				return 0;
			}
			if (c->pos + 1 >= c->len || c->p[c->pos + 1] < '0' || c->p[c->pos + 1] > '9')
				return perr(c, start, "unexpected character");
			dig = c->pos + 1;
		} else {
			dig = c->pos;
		}
		if (!match_integer(c->p, c->len, dig, &end) &&
		    !match_float(c->p, c->len, dig, &end))
			return perr(c, start, "unexpected character");
		c->pos = end;
		*kind = 0;
		*from = (size_t) start;
		*to = c->pos;
		return 0;
	}
	if (is_ident_char(ch)) {
		while (c->pos < c->len && is_ident_char(c->p[c->pos]))
			c->pos++;
		*kind = 1;
		*from = (size_t) start;
		*to = c->pos;
		return 0;
	}
	return perr(c, start, "unexpected character");
}

static int skip_json_value(struct pctx *c);
static int skip_text_value(struct pctx *c);

static int skip_json_value(struct pctx *c)
{
	int start, ch;

	skip_ws(c, 0);
	if (c->pos >= c->len)
		return perr(c, (int) c->pos, "unexpected end of JSON");
	start = (int) c->pos;
	ch = (unsigned char) c->p[c->pos];
	if (ch == '{') {
		if (++c->depth > MAX_DEPTH)
			return perr(c, start, "JSON nests too deeply");
		c->pos++;
		skip_ws(c, 0);
		if (c->pos < c->len && c->p[c->pos] == '}') {
			c->pos++;
			c->depth--;
			return 0;
		}
		for (;;) {
			skip_ws(c, 0);
			if (c->pos >= c->len || c->p[c->pos] != '"')
				return perr(c, (int) c->pos, "expected a string key");
			if (scan_string(c, 1, NULL, NULL, 0))
				return -1;
			skip_ws(c, 0);
			if (c->pos >= c->len || c->p[c->pos] != ':')
				return perr(c, (int) c->pos, "expected ':'");
			c->pos++;
			if (skip_json_value(c))
				return -1;
			skip_ws(c, 0);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == '}') {
				c->pos++;
				c->depth--;
				return 0;
			}
			return perr(c, (int) c->pos, "expected ',' or '}'");
		}
	}
	if (ch == '[') {
		if (++c->depth > MAX_DEPTH)
			return perr(c, start, "JSON nests too deeply");
		c->pos++;
		skip_ws(c, 0);
		if (c->pos < c->len && c->p[c->pos] == ']') {
			c->pos++;
			c->depth--;
			return 0;
		}
		for (;;) {
			if (skip_json_value(c))
				return -1;
			skip_ws(c, 0);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				c->depth--;
				return 0;
			}
			return perr(c, (int) c->pos, "expected ',' or ']'");
		}
	}
	if (ch == '"')
		return scan_string(c, 1, NULL, NULL, 0);
	if (ch == 't' || ch == 'f' || ch == 'n') {
		static const char *const lit[] = {"true", "false", "null"};
		int k;
		for (k = 0; k < 3; k++) {
			size_t l = strlen(lit[k]);
			if (c->p[c->pos] == lit[k][0] && c->len - c->pos >= l &&
			    memcmp(c->p + c->pos, lit[k], l) == 0) {
				c->pos += l;
				return 0;
			}
		}
		return perr(c, start, "bad JSON literal");
	}
	if (ch == '-' || (ch >= '0' && ch <= '9'))
		return json_scan_number(c);
	return perr(c, start, "unexpected character in JSON");
}

static int text_blob_at(const struct pctx *c)
{
	return c->pos + 2 < c->len && c->p[c->pos] == '0' &&
	       (c->p[c->pos + 1] == 'x' || c->p[c->pos + 1] == 'X') &&
	       c->p[c->pos + 2] == '"';
}

static int skip_text_value(struct pctx *c)
{
	int start, ch;

	skip_ws(c, 1);
	if (c->pos >= c->len)
		return perr(c, (int) c->pos, "unexpected end of input");
	start = (int) c->pos;
	ch = (unsigned char) c->p[c->pos];
	if (ch == '(') {
		if (++c->depth > MAX_DEPTH)
			return perr(c, start, "value nests too deeply");
		c->pos++;
		for (;;) {
			size_t ks;
			skip_ws(c, 1);
			if (c->pos < c->len && c->p[c->pos] == ')') {
				c->pos++;
				c->depth--;
				return 0;
			}
			ks = c->pos;
			while (c->pos < c->len && is_ident_char(c->p[c->pos]))
				c->pos++;
			if (c->pos == ks)
				return perr(c, (int) c->pos, "expected a field name");
			skip_ws(c, 1);
			if (c->pos >= c->len || c->p[c->pos] != '=')
				return perr(c, (int) c->pos, "expected '='");
			c->pos++;
			if (skip_text_value(c))
				return -1;
			skip_ws(c, 1);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ')') {
				c->pos++;
				c->depth--;
				return 0;
			}
			return perr(c, (int) c->pos, "expected ',' or ')'");
		}
	}
	if (ch == '[') {
		if (++c->depth > MAX_DEPTH)
			return perr(c, start, "value nests too deeply");
		c->pos++;
		for (;;) {
			skip_ws(c, 1);
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				c->depth--;
				return 0;
			}
			if (skip_text_value(c))
				return -1;
			skip_ws(c, 1);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				c->depth--;
				return 0;
			}
			return perr(c, (int) c->pos, "expected ',' or ']'");
		}
	}
	if (ch == '"')
		return scan_string(c, 0, NULL, NULL, 0);
	if (text_blob_at(c))
		return scan_hex_blob(c, NULL, NULL);
	{
		int kind;
		size_t a, b;
		return scan_text_word(c, &kind, &a, &b);
	}
}

static int syntax_scan(struct pctx *c, int json)
{
	size_t save = c->pos;
	int depth = c->depth;
	int rc = json ? skip_json_value(c) : skip_text_value(c);

	if (rc == 0) {
		skip_ws(c, !json);
		if (c->pos != c->len)
			rc = perr(c, (int) c->pos, "trailing characters after the value");
	}
	if (rc == 0) {
		c->pos = save;
		c->depth = depth;
	}
	return rc;
}

static int json_lit(struct pctx *c, int *which)
{
	static const char *const lit[] = {"true", "false", "null"};
	int start = (int) c->pos;
	int k;

	for (k = 0; k < 3; k++) {
		size_t l = strlen(lit[k]);
		if (c->p[c->pos] == lit[k][0] && c->len - c->pos >= l &&
		    memcmp(c->p + c->pos, lit[k], l) == 0) {
			c->pos += l;
			*which = k;
			return 0;
		}
	}
	return perr(c, start, "bad JSON literal");
}

static int read_atom(struct bctx *b, struct pctx *c, struct leaf *L)
{
	int start, ch, kind, which = 0;
	size_t a, z, n = 0;

	leaf_init(L);
	skip_ws(c, !b->json);
	if (c->pos >= c->len) {
		if (b->json)
			return perr(c, (int) c->pos, "unexpected end of JSON");
		return perr(c, (int) c->pos, "unexpected end of input");
	}
	start = (int) c->pos;
	ch = (unsigned char) c->p[c->pos];
	L->v.off = start;
	if (b->json) {
		if (ch == '"') {
			size_t save = c->pos;
			if (scan_string(c, 1, NULL, &n, 0))
				goto fail;
			if (sbuf_room(&L->buf, n + 1)) {
				perr(c, start, "out of memory");
				goto fail;
			}
			c->pos = save;
			if (scan_string(c, 1, L->buf.p, &n, 1))
				goto fail;
			L->buf.n = n;
			L->v.kind = V_STR;
			leaf_bind(L);
			return 0;
		}
		if (ch == 't' || ch == 'f' || ch == 'n') {
			if (json_lit(c, &which))
				goto fail;
			L->v.kind = which == 2 ? V_NULL : V_BOOL;
			L->v.s = which == 0 ? lit_true : which == 1 ? lit_false : lit_null;
			L->v.n = strlen(L->v.s);
			return 0;
		}
		if (ch == '-' || (ch >= '0' && ch <= '9')) {
			size_t save = c->pos;
			if (json_scan_number(c))
				goto fail;
			if (sbuf_copy(&L->buf, c->p + save, c->pos - save)) {
				perr(c, start, "out of memory");
				goto fail;
			}
			L->v.kind = V_NUM;
			leaf_bind(L);
			return 0;
		}
		perr(c, start, "unexpected character in JSON");
		goto fail;
	}
	if (ch == '"') {
		size_t save = c->pos;
		if (scan_string(c, 0, NULL, &n, 0))
			goto fail;
		if (sbuf_room(&L->buf, n + 1)) {
			perr(c, start, "out of memory");
			goto fail;
		}
		c->pos = save;
		if (scan_string(c, 0, L->buf.p, &n, 1))
			goto fail;
		L->buf.n = n;
		L->v.kind = V_STR;
		leaf_bind(L);
		return 0;
	}
	if (text_blob_at(c)) {
		size_t save = c->pos;
		if (scan_hex_blob(c, NULL, &n))
			goto fail;
		if (sbuf_room(&L->buf, n + 1)) {
			perr(c, start, "out of memory");
			goto fail;
		}
		c->pos = save;
		if (scan_hex_blob(c, (uint8_t *) L->buf.p, &n))
			goto fail;
		L->buf.n = n;
		if (n < L->buf.cap)
			L->buf.p[n] = '\0';
		L->v.kind = V_STR;
		L->v.blob = 1;
		leaf_bind(L);
		return 0;
	}
	if (scan_text_word(c, &kind, &a, &z))
		goto fail;
	if (sbuf_copy(&L->buf, c->p + a, z - a)) {
		perr(c, start, "out of memory");
		goto fail;
	}
	L->v.kind = kind ? V_IDENT : V_NUM;
	leaf_bind(L);
	return 0;
fail:
	leaf_free(L);
	return -1;
}

static int container_ch(int json, int ch)
{
	if (ch < 0)
		return 0;
	if (json)
		return ch == '{' || ch == '[';
	return ch == '(' || ch == '[';
}

static int take_json_null(struct pctx *c)
{
	skip_ws(c, 0);
	if (c->len - c->pos >= 4 && memcmp(c->p + c->pos, "null", 4) == 0) {
		c->pos += 4;
		return 1;
	}
	return 0;
}

static const char *scalar_what(int kind)
{
	switch (kind) {
	case CAPN_DYN_BOOL:
		return "expected true or false";
	case CAPN_DYN_FLOAT32:
	case CAPN_DYN_FLOAT64:
		return "expected a number";
	case CAPN_DYN_ENUM:
		return "expected an enumerant name";
	default:
		return "expected an integer";
	}
}

static int skip_current(struct pctx *c, int json)
{
	return json ? skip_json_value(c) : skip_text_value(c);
}

/* Text or data bytes land in the segment. A text value keeps the NUL. */
static int store_decoded(struct bctx *b, struct pctx *c, int json, int blob,
                         struct capn_segment *seg, int with_nul, capn_ptr *out,
                         int off, const char *oom_msg)
{
	size_t save, n = 0;
	capn_list8 l;
	int rc;

	save = c->pos;
	if (blob)
		rc = scan_hex_blob(c, NULL, &n);
	else
		rc = scan_string(c, json, NULL, &n, 0);
	if (rc)
		return -1;
	if (with_nul) {
		if (n > (size_t) INT_MAX)
			return berr_off(b, off, "text too long");
	} else if (n > 0x1fffffffu) {
		return berr_off(b, off, "data too long");
	}
	l = capn_new_list8(seg, (int) n + (with_nul ? 1 : 0));
	if (l.p.type == CAPN_NULL || ((n + (with_nul ? 1 : 0)) > 0 && l.p.data == NULL))
		return berr_off(b, off, "%s", oom_msg);
	c->pos = save;
	if (blob)
		rc = scan_hex_blob(c, (uint8_t *) l.p.data, &n);
	else if (n || !with_nul)
		rc = scan_string(c, json, n ? l.p.data : NULL, &n, 0);
	else
		rc = scan_string(c, json, NULL, &n, 0);
	if (rc)
		return -1;
	if (with_nul)
		l.p.data[n] = '\0';
	*out = l.p;
	return 0;
}

static int store_text_slot(struct bctx *b, struct pctx *c, capn_ptr container, int slot)
{
	int ch, off;
	capn_ptr p;

	ch = peek_ch(c, !b->json, &off);
	if (ch == '"') {
		if (store_decoded(b, c, b->json, 0, container.seg, 1, &p, off,
		                  "could not store text"))
			return -1;
		if (capn_setp(container, slot, p))
			return berr_off(b, off, "could not store text");
		return 0;
	}
	if (b->json && take_json_null(c))
		return berr_off(b, off, "expected text");
	if (skip_current(c, b->json))
		return -1;
	return berr_off(b, off, "expected text");
}

static int stream_list(struct bctx *b, struct pctx *c, struct capn_segment *seg,
                       const struct capn_dyn_type *lt, const struct frame *fr,
                       capn_ptr *out);
static int stream_one(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                      const struct frame *fr, capn_ptr st, int nested);

static int stream_data_array(struct bctx *b, struct pctx *c, struct capn_segment *seg,
                             capn_ptr *out, int off)
{
	size_t save;
	int cnt = 0, i, start_depth;
	capn_list8 l;
	struct capn_dyn_type t;

	if (++c->depth > MAX_DEPTH)
		return perr(c, off, "JSON nests too deeply");
	c->pos++;
	save = c->pos;
	start_depth = c->depth;
	c->pos = save;
	{
		int n = 0;
		skip_ws(c, 0);
		if (c->pos < c->len && c->p[c->pos] == ']') {
			c->pos++;
			cnt = 0;
		} else {
			for (;;) {
				if (skip_json_value(c))
					return -1;
				if (n == INT_MAX)
					return perr(c, off, "out of memory");
				n++;
				skip_ws(c, 0);
				if (c->pos < c->len && c->p[c->pos] == ',') {
					c->pos++;
					continue;
				}
				if (c->pos < c->len && c->p[c->pos] == ']') {
					c->pos++;
					cnt = n;
					break;
				}
				return perr(c, (int) c->pos, "expected ',' or ']'");
			}
		}
	}
	c->pos = save;
	c->depth = start_depth;
	l = capn_new_list8(seg, cnt);
	if (l.p.type == CAPN_NULL || (cnt > 0 && l.p.data == NULL)) {
		c->depth--;
		return berr_off(b, off, "out of memory");
	}
	memset(&t, 0, sizeof t);
	t.kind = CAPN_DYN_UINT8;
	i = 0;
	skip_ws(c, 0);
	if (c->pos < c->len && c->p[c->pos] == ']') {
		c->pos++;
	} else {
		for (;;) {
			struct leaf L;
			uint64_t bits = 0;
			int ch = peek_ch(c, 0, NULL);
			if (container_ch(1, ch)) {
				if (skip_json_value(c))
					return -1;
				return berr_off(b, off, "expected an integer");
			}
			if (read_atom(b, c, &L))
				return -1;
			if (parse_scalar(b, &t, &L.v, &bits)) {
				leaf_free(&L);
				return -1;
			}
			leaf_free(&L);
			capn_set8(l, i, (uint8_t) bits);
			i++;
			skip_ws(c, 0);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				break;
			}
			return perr(c, (int) c->pos, "expected ',' or ']'");
		}
	}
	c->depth--;
	*out = l.p;
	(void) i;
	(void) cnt;
	return 0;
}

static int stream_data_value(struct bctx *b, struct pctx *c, const struct capn_dyn_field *f,
                             struct capn_segment *seg, capn_ptr *out)
{
	int ch, off;

	ch = peek_ch(c, !b->json, &off);
	if (b->json && take_json_null(c))
		return berr_off(b, off, "expected data");
	if (b->json && f != NULL && f->json_data != 0) {
		struct leaf L;
		int rc;
		if (ch != '"') {
			if (skip_current(c, 1))
				return -1;
			return berr_off(b, off, "expected a string for %s", f->name);
		}
		if (read_atom(b, c, &L))
			return -1;
		rc = 0;
		{
			uint8_t *raw = NULL;
			int rn = 0;
			capn_list8 l;
			if (f->json_data == 1) {
				if (decode_base64(L.v.s, L.v.n, &raw, &rn) != 0)
					rc = berr_off(b, off, "invalid base64");
			} else if (decode_hex(L.v.s, L.v.n, &raw, &rn) != 0) {
				rc = berr_off(b, off, "invalid hex");
			}
			if (rc == 0) {
				l = capn_new_list8(seg, rn);
				if (l.p.type == CAPN_NULL || (rn > 0 && l.p.data == NULL)) {
					free(raw);
					rc = berr_off(b, off, "out of memory");
				} else {
					if (rn)
						memcpy(l.p.data, raw, (size_t) rn);
					free(raw);
					*out = l.p;
				}
			} else {
				free(raw);
			}
		}
		leaf_free(&L);
		return rc;
	}
	if (!b->json && (ch == '"' || text_blob_at(c)))
		return store_decoded(b, c, 0, text_blob_at(c), seg, 0, out, off, "out of memory");
	if (b->json && ch == '[')
		return stream_data_array(b, c, seg, out, off);
	if (skip_current(c, b->json))
		return -1;
	return berr_off(b, off, "expected data");
}

static int read_scalar_bits(struct bctx *b, struct pctx *c, const struct capn_dyn_type *t,
                            uint64_t *bits)
{
	int ch, off;
	struct leaf L;
	int rc;

	ch = peek_ch(c, !b->json, &off);
	if (t->kind == CAPN_DYN_ENUM && enum_bad(t->en))
		return berr_off(b, off, "malformed enum descriptor");
	if (container_ch(b->json, ch)) {
		if (skip_current(c, b->json))
			return -1;
		return berr_off(b, off, "%s", scalar_what(t->kind));
	}
	if (read_atom(b, c, &L))
		return -1;
	rc = parse_scalar(b, t, &L.v, bits);
	leaf_free(&L);
	return rc;
}

static int stream_elem(struct bctx *b, struct pctx *c, const struct capn_dyn_type *et,
                       const struct frame *efr, struct capn_segment *seg, capn_ptr list, int i)
{
	uint64_t bits = 0;

	switch (et->kind) {
	case CAPN_DYN_VOID:
		return skip_current(c, b->json);
	case CAPN_DYN_BOOL: {
		capn_list1 l;
		l.p = list;
		if (read_scalar_bits(b, c, et, &bits))
			return -1;
		capn_set1(l, i, (int) bits);
		return 0;
	}
	case CAPN_DYN_INT8:
	case CAPN_DYN_UINT8: {
		capn_list8 l;
		l.p = list;
		if (read_scalar_bits(b, c, et, &bits))
			return -1;
		capn_set8(l, i, (uint8_t) bits);
		return 0;
	}
	case CAPN_DYN_INT16:
	case CAPN_DYN_UINT16:
	case CAPN_DYN_ENUM: {
		capn_list16 l;
		l.p = list;
		if (read_scalar_bits(b, c, et, &bits))
			return -1;
		capn_set16(l, i, (uint16_t) bits);
		return 0;
	}
	case CAPN_DYN_INT32:
	case CAPN_DYN_UINT32:
	case CAPN_DYN_FLOAT32: {
		capn_list32 l;
		l.p = list;
		if (read_scalar_bits(b, c, et, &bits))
			return -1;
		capn_set32(l, i, (uint32_t) bits);
		return 0;
	}
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT64: {
		capn_list64 l;
		l.p = list;
		if (read_scalar_bits(b, c, et, &bits))
			return -1;
		capn_set64(l, i, bits);
		return 0;
	}
	case CAPN_DYN_TEXT:
		return store_text_slot(b, c, list, i);
	case CAPN_DYN_DATA: {
		capn_ptr d;
		if (stream_data_value(b, c, NULL, seg, &d))
			return -1;
		return capn_setp(list, i, d) ? berr_off(b, (int) c->pos, "could not store data") : 0;
	}
	case CAPN_DYN_LIST: {
		capn_ptr sub;
		if (stream_list(b, c, seg, et, efr, &sub))
			return -1;
		return capn_setp(list, i, sub) ? berr_off(b, (int) c->pos, "could not store list") : 0;
	}
	case CAPN_DYN_STRUCT: {
		struct frame nf;
		capn_ptr elt;
		if (et->st == NULL)
			return berr_off(b, (int) c->pos, "list of a type without a descriptor");
		elt = capn_getp(list, i, 0);
		enter_struct(&nf, et, efr);
		return stream_one(b, c, et->st, &nf, elt, 1);
	}
	default:
		if (skip_current(c, b->json))
			return -1;
		return berr_off(b, (int) c->pos, "cannot build a list of this type");
	}
}

static int count_list(struct pctx *c, int json, int *cnt)
{
	int n = 0;

	if (json) {
		skip_ws(c, 0);
		if (c->pos < c->len && c->p[c->pos] == ']') {
			c->pos++;
			*cnt = 0;
			return 0;
		}
		for (;;) {
			if (skip_json_value(c))
				return -1;
			if (n == INT_MAX)
				return perr(c, (int) c->pos, "out of memory");
			n++;
			skip_ws(c, 0);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				*cnt = n;
				return 0;
			}
			return perr(c, (int) c->pos, "expected ',' or ']'");
		}
	}
	for (;;) {
		skip_ws(c, 1);
		if (c->pos < c->len && c->p[c->pos] == ']') {
			c->pos++;
			*cnt = n;
			return 0;
		}
		if (skip_text_value(c))
			return -1;
		if (n == INT_MAX)
			return perr(c, (int) c->pos, "out of memory");
		n++;
		skip_ws(c, 1);
		if (c->pos < c->len && c->p[c->pos] == ',') {
			c->pos++;
			continue;
		}
		if (c->pos < c->len && c->p[c->pos] == ']') {
			c->pos++;
			*cnt = n;
			return 0;
		}
		return perr(c, (int) c->pos, "expected ',' or ']'");
	}
}

static int fill_list(struct bctx *b, struct pctx *c, const struct capn_dyn_type *et,
                     const struct frame *efr, struct capn_segment *seg, capn_ptr list, int cnt)
{
	int i = 0;
	int json = b->json;

	if (json) {
		skip_ws(c, 0);
		if (c->pos < c->len && c->p[c->pos] == ']') {
			c->pos++;
			return i == cnt ? 0 : perr(c, (int) c->pos, "expected ',' or ']'");
		}
		for (;;) {
			if (i >= cnt)
				return perr(c, (int) c->pos, "expected ',' or ']'");
			if (stream_elem(b, c, et, efr, seg, list, i))
				return -1;
			i++;
			skip_ws(c, 0);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				break;
			}
			return perr(c, (int) c->pos, "expected ',' or ']'");
		}
	} else {
		for (;;) {
			skip_ws(c, 1);
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				break;
			}
			if (i >= cnt)
				return perr(c, (int) c->pos, "expected ',' or ']'");
			if (stream_elem(b, c, et, efr, seg, list, i))
				return -1;
			i++;
			skip_ws(c, 1);
			if (c->pos < c->len && c->p[c->pos] == ',') {
				c->pos++;
				continue;
			}
			if (c->pos < c->len && c->p[c->pos] == ']') {
				c->pos++;
				break;
			}
			return perr(c, (int) c->pos, "expected ',' or ']'");
		}
	}
	if (i != cnt)
		return perr(c, (int) c->pos, "expected ',' or ']'");
	return 0;
}

static int stream_list(struct bctx *b, struct pctx *c, struct capn_segment *seg,
                       const struct capn_dyn_type *lt, const struct frame *fr,
                       capn_ptr *out)
{
	const struct frame *efr = fr;
	const struct capn_dyn_type *et;
	int ch, off, cnt = 0, depth_at;
	size_t save;
	capn_ptr list;
	const char *deep = b->json ? "JSON nests too deeply" : "value nests too deeply";

	ch = peek_ch(c, !b->json, &off);
	if (b->json && take_json_null(c))
		return berr_off(b, off, "expected a list");
	if (ch != '[') {
		if (skip_current(c, b->json))
			return -1;
		return berr_off(b, off, "expected a list");
	}
	if (++c->depth > MAX_DEPTH)
		return perr(c, off, "%s", deep);
	c->pos++;
	save = c->pos;
	depth_at = c->depth;
	if (count_list(c, b->json, &cnt))
		return -1;
	c->pos = save;
	c->depth = depth_at;
	et = resolve(lt->elem, &efr);
	switch (et->kind) {
	case CAPN_DYN_VOID:
		list = capn_new_list(seg, cnt, 0, 0);
		break;
	case CAPN_DYN_BOOL: {
		capn_list1 l = capn_new_list1(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT8:
	case CAPN_DYN_UINT8: {
		capn_list8 l = capn_new_list8(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT16:
	case CAPN_DYN_UINT16:
	case CAPN_DYN_ENUM: {
		capn_list16 l = capn_new_list16(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT32:
	case CAPN_DYN_UINT32:
	case CAPN_DYN_FLOAT32: {
		capn_list32 l = capn_new_list32(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT64: {
		capn_list64 l = capn_new_list64(seg, cnt);
		list = l.p;
		break;
	}
	case CAPN_DYN_STRUCT:
		if (et->st == NULL)
			return berr_off(b, off, "list of a type without a descriptor");
		list = capn_new_struct_list(seg, cnt, et->st->data_words * 8, et->st->pointers);
		break;
	case CAPN_DYN_TEXT:
	case CAPN_DYN_DATA:
	case CAPN_DYN_LIST:
		list = capn_new_ptr_list(seg, cnt);
		break;
	default:
		return berr_off(b, off, "cannot build a list of this type");
	}
	if (list.type == CAPN_NULL)
		return berr_off(b, off, "could not allocate the list");
	if (b->json && cnt > 0 && jtype_dup(et))
		return berr_off(b, -1, "duplicate JSON key");
	if (fill_list(b, c, et, efr, seg, list, cnt))
		return -1;
	c->depth--;
	*out = list;
	return 0;
}

static int stream_json_body(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                            const struct frame *fr, capn_ptr st);
static int stream_text_body(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                            const struct frame *fr, capn_ptr st);

static int stream_one(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                      const struct frame *fr, capn_ptr st, int nested)
{
	int ch, off;

	ch = peek_ch(c, !b->json, &off);
	if (b->json) {
		if (ch != '{')
			return berr_off(b, off, "expected an object for %s", s->name ? s->name : "");
		return stream_json_body(b, c, s, fr, st);
	}
	if (ch == '(')
		return stream_text_body(b, c, s, fr, st);
	if (!nested)
		return berr_off(b, off, "expected an object for %s", s->name ? s->name : "");
	if (ch == '[') {
		if (skip_text_value(c))
			return -1;
		return berr_off(b, off, "expected an object for %s", s->name ? s->name : "");
	}
	{
		struct leaf L;
		int rc;
		if (read_atom(b, c, &L))
			return -1;
		rc = fill_first_field(b, s, fr, st, &L.v);
		leaf_free(&L);
		return rc;
	}
}

static int stream_struct_slot(struct bctx *b, struct pctx *c, const struct capn_dyn_field *f,
                              const struct capn_dyn_type *rt, const struct frame *ffr,
                              capn_ptr st)
{
	int ch, off;
	struct frame nf;
	capn_ptr sub;

	ch = peek_ch(c, !b->json, &off);
	if (b->json && take_json_null(c))
		return berr_off(b, off, "expected an object");
	if (rt->st == NULL)
		return berr_off(b, off, "field %s has no descriptor", f->name);
	sub = capn_new_struct(st.seg, rt->st->data_words * 8, rt->st->pointers);
	if (sub.type == CAPN_NULL)
		return berr_off(b, off, "could not allocate the struct");
	enter_struct(&nf, rt, ffr);
	if (stream_one(b, c, rt->st, &nf, sub, 1))
		return -1;
	if (capn_setp(st, (int) f->offset, sub))
		return berr_off(b, off, "could not store struct");
	(void) ch;
	return 0;
}

static int stream_field_value(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                              const struct frame *fr, capn_ptr st, const struct capn_dyn_field *f)
{
	const struct frame *ffr = fr;
	const struct capn_dyn_type *rt = resolve(&f->type, &ffr);
	int ch, off;

	ch = peek_ch(c, !b->json, &off);
	if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
	    capn_dyn_set_which(s, st, f) != 0)
		return berr_off(b, off, "cannot select %s", f->name);
	if (f->is_group) {
		if (rt->st == NULL)
			return berr_off(b, off, "group %s has no descriptor", f->name);
		return stream_one(b, c, rt->st, fr, st, 1);
	}
	switch (rt->kind) {
	case CAPN_DYN_VOID:
		return skip_current(c, b->json);
	case CAPN_DYN_TEXT:
		if (b->json && take_json_null(c))
			return berr_off(b, off, "expected text");
		return store_text_slot(b, c, st, (int) f->offset);
	case CAPN_DYN_DATA: {
		capn_ptr d;
		memset(&d, 0, sizeof d);
		if (stream_data_value(b, c, f, st.seg, &d))
			return -1;
		if (d.type == CAPN_NULL && !b->json)
			return 0;
		return capn_setp(st, (int) f->offset, d) ? berr_off(b, off, "could not store data") : 0;
	}
	case CAPN_DYN_LIST: {
		capn_ptr l;
		if (stream_list(b, c, st.seg, rt, ffr, &l))
			return -1;
		return capn_setp(st, (int) f->offset, l) ? berr_off(b, off, "could not store list") : 0;
	}
	case CAPN_DYN_STRUCT:
		return stream_struct_slot(b, c, f, rt, ffr, st);
	case CAPN_DYN_INTERFACE:
	case CAPN_DYN_ANYPOINTER:
	case CAPN_DYN_PARAM:
		if (skip_current(c, b->json))
			return -1;
		return berr_off(b, off, "field %s cannot be set from text or JSON", f->name);
	default: {
		struct leaf L;
		int rc;
		if (b->json && jparam_dup(f, rt))
			return berr_off(b, -1, "duplicate JSON key");
		if (container_ch(b->json, ch)) {
			if (rt->kind == CAPN_DYN_ENUM && enum_bad(rt->en))
				return berr_off(b, off, "malformed enum descriptor");
			if (skip_current(c, b->json))
				return -1;
			return berr_off(b, off, "%s", scalar_what(rt->kind));
		}
		if (read_atom(b, c, &L))
			return -1;
		rc = assign_field(b, s, fr, st, f, rt, ffr, &L.v);
		leaf_free(&L);
		return rc;
	}
	}
}

static int stream_json_tag(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                           capn_ptr st)
{
	int ch, off, i;
	struct leaf L;
	const struct capn_dyn_field *mem = NULL;
	int rc = 0;

	ch = peek_ch(c, 0, &off);
	if (ch != '"') {
		if (skip_json_value(c))
			return -1;
		return berr_off(b, off, "discriminator must be a string");
	}
	if (read_atom(b, c, &L))
		return -1;
	for (i = 0; i < s->nfields; i++) {
		if (s->fields[i].discriminant != CAPN_DYN_NO_DISCRIMINANT &&
		    strcmp(json_key(&s->fields[i]), L.v.s) == 0) {
			mem = &s->fields[i];
			break;
		}
	}
	if (mem == NULL) {
		leaf_free(&L);
		return 0;
	}
	if (capn_dyn_set_which(s, st, mem) != 0)
		rc = berr_off(b, off, "cannot select %s", mem->name);
	else if (clear_slot(st, mem) != 0)
		rc = berr_off(b, off, "cannot clear %s", mem->name);
	else if (union_seen_add(b, union_disc_ptr(st, s)) != 0)
		rc = berr_off(b, off, "out of memory");
	leaf_free(&L);
	return rc;
}

/* 0 applied, 1 the value is still at pos and needs its tag, -1 error. */
static int apply_json_key(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                          const struct frame *fr, capn_ptr st, const char *key)
{
	struct jhit h;
	struct frame owned[8];
	struct vnode atv;
	const struct capn_dyn_struct *curs;
	const struct frame *curf;
	capn_ptr cur;
	int ncont, walked, off;

	skip_ws(c, 0);
	off = (int) c->pos;
	memset(&h, 0, sizeof h);
	memset(&atv, 0, sizeof atv);
	atv.off = off;
	if (!jfind(s, fr, key, &h, 0))
		return skip_json_value(c);
	ncont = h.kind == J_FIELD ? h.n - 1 : h.n;
	if (h.kind == J_FIELD && h.n < 1)
		return berr_off(b, off, "expected an object for %s", s->name ? s->name : "");
	walked = jwalk(b, &atv, s, fr, st, &h, ncont, owned, &curs, &curf, &cur);
	if (walked > 0)
		return 1;
	if (walked != 0)
		return -1;
	if (h.kind == J_TAG)
		return stream_json_tag(b, c, curs, cur);
	if (h.kind == J_VALUE) {
		const struct capn_dyn_field *mem;
		if (!union_seen_has(b, union_disc_ptr(cur, curs)))
			return 1;
		mem = active_union_field(curs, cur);
		if (mem == NULL)
			return berr_off(b, off, "union value without a selected member");
		return stream_field_value(b, c, curs, curf, cur, mem);
	}
	return stream_field_value(b, c, h.step[h.n - 1].owner, curf, cur, h.step[h.n - 1].f);
}

static int hold_add(struct pctx *c, struct jhold **holds, int *nh, int *cap, const char *key,
                    size_t begin, size_t end)
{
	struct jhold *nbuf;
	char *copy;
	int ncap;

	if (*nh == *cap) {
		ncap = *cap ? *cap * 2 : 4;
		nbuf = (struct jhold *) realloc(*holds, (size_t) ncap * sizeof *nbuf);
		if (nbuf == NULL)
			return perr(c, (int) begin, "out of memory");
		*holds = nbuf;
		*cap = ncap;
	}
	copy = (char *) malloc(strlen(key) + 1);
	if (copy == NULL)
		return perr(c, (int) begin, "out of memory");
	memcpy(copy, key, strlen(key) + 1);
	(*holds)[*nh].key = copy;
	(*holds)[*nh].begin = begin;
	(*holds)[*nh].end = end;
	(*nh)++;
	return 0;
}

static void hold_free(struct jhold *holds, int nh)
{
	int i;
	for (i = 0; i < nh; i++)
		free(holds[i].key);
	free(holds);
}

static int stream_json_body(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                            const struct frame *fr, capn_ptr st)
{
	int start = (int) c->pos;
	int cl;
	struct jhold *holds = NULL;
	int nh = 0, cap = 0;
	size_t endpos;

	if (++c->depth > MAX_DEPTH)
		return perr(c, start, "JSON nests too deeply");
	c->pos++;
	if (s->json_dup) {
		c->depth--;
		return berr_off(b, -1, "duplicate JSON key");
	}
	cl = field_names_clash(NULL, NULL, s, NULL);
	if (cl < 0) {
		c->depth--;
		return berr_off(b, -1, "out of memory");
	}
	if (cl > 0) {
		c->depth--;
		return berr_off(b, -1, "duplicate JSON key");
	}
	skip_ws(c, 0);
	if (c->pos < c->len && c->p[c->pos] == '}') {
		c->pos++;
		c->depth--;
		return 0;
	}
	for (;;) {
		struct sbuf key;
		int rc;
		sbuf_init(&key);
		skip_ws(c, 0);
		if (c->pos >= c->len || c->p[c->pos] != '"') {
			hold_free(holds, nh);
			return perr(c, (int) c->pos, "expected a string key");
		}
		{
			size_t save = c->pos, n = 0;
			int koff = (int) c->pos;
			if (scan_string(c, 1, NULL, &n, 0)) {
				hold_free(holds, nh);
				return -1;
			}
			if (sbuf_room(&key, n + 1)) {
				hold_free(holds, nh);
				return perr(c, koff, "out of memory");
			}
			c->pos = save;
			if (scan_string(c, 1, key.p, &n, 1)) {
				sbuf_free(&key);
				hold_free(holds, nh);
				return -1;
			}
			key.n = n;
		}
		skip_ws(c, 0);
		if (c->pos >= c->len || c->p[c->pos] != ':') {
			sbuf_free(&key);
			hold_free(holds, nh);
			return perr(c, (int) c->pos, "expected ':'");
		}
		c->pos++;
		rc = apply_json_key(b, c, s, fr, st, key.p);
		if (rc < 0) {
			sbuf_free(&key);
			hold_free(holds, nh);
			return -1;
		}
		if (rc > 0) {
			size_t begin = c->pos;
			if (skip_json_value(c)) {
				sbuf_free(&key);
				hold_free(holds, nh);
				return -1;
			}
			if (hold_add(c, &holds, &nh, &cap, key.p, begin, c->pos)) {
				sbuf_free(&key);
				hold_free(holds, nh);
				return -1;
			}
		}
		sbuf_free(&key);
		skip_ws(c, 0);
		if (c->pos < c->len && c->p[c->pos] == ',') {
			c->pos++;
			continue;
		}
		if (c->pos < c->len && c->p[c->pos] == '}') {
			c->pos++;
			break;
		}
		hold_free(holds, nh);
		return perr(c, (int) c->pos, "expected ',' or '}'");
	}
	endpos = c->pos;
	while (nh > 0) {
		int w = 0, j;
		for (j = 0; j < nh; j++) {
			int rc;
			c->pos = holds[j].begin;
			rc = apply_json_key(b, c, s, fr, st, holds[j].key);
			if (rc < 0) {
				hold_free(holds, nh);
				return -1;
			}
			if (rc > 0)
				holds[w++] = holds[j];
			else
				free(holds[j].key);
		}
		if (w == nh)
			break;
		nh = w;
	}
	hold_free(holds, nh);
	c->pos = endpos;
	c->depth--;
	return 0;
}

static int stream_text_body(struct bctx *b, struct pctx *c, const struct capn_dyn_struct *s,
                            const struct frame *fr, capn_ptr st)
{
	int start = (int) c->pos;

	if (++c->depth > MAX_DEPTH)
		return perr(c, start, "value nests too deeply");
	c->pos++;
	for (;;) {
		struct sbuf key;
		size_t ks;
		const struct capn_dyn_field *f;
		sbuf_init(&key);
		skip_ws(c, 1);
		if (c->pos < c->len && c->p[c->pos] == ')') {
			c->pos++;
			c->depth--;
			sbuf_free(&key);
			return 0;
		}
		ks = c->pos;
		while (c->pos < c->len && is_ident_char(c->p[c->pos]))
			c->pos++;
		if (c->pos == ks) {
			sbuf_free(&key);
			return perr(c, (int) c->pos, "expected a field name");
		}
		if (sbuf_copy(&key, c->p + ks, c->pos - ks)) {
			sbuf_free(&key);
			return perr(c, (int) ks, "out of memory");
		}
		skip_ws(c, 1);
		if (c->pos >= c->len || c->p[c->pos] != '=') {
			sbuf_free(&key);
			return perr(c, (int) c->pos, "expected '='");
		}
		c->pos++;
		f = capn_dyn_find_field(s, key.p);
		if (f == NULL) {
			int off, rc;
			const char *name = s->name != NULL ? s->name : "";
			peek_ch(c, 1, &off);
			if (skip_text_value(c)) {
				sbuf_free(&key);
				return -1;
			}
			rc = berr_off(b, off, "no field named %s in %s", key.p, name);
			sbuf_free(&key);
			return rc;
		}
		sbuf_free(&key);
		if (stream_field_value(b, c, s, fr, st, f))
			return -1;
		skip_ws(c, 1);
		if (c->pos < c->len && c->p[c->pos] == ',') {
			c->pos++;
			continue;
		}
		if (c->pos < c->len && c->p[c->pos] == ')') {
			c->pos++;
			c->depth--;
			return 0;
		}
		return perr(c, (int) c->pos, "expected ',' or ')'");
	}
}

static int decode(const struct capn_dyn_struct *s, const char *in, size_t len, int json,
                  struct capn_segment *seg, capn_ptr *out, struct capn_dyn_error *err)
{
	struct pctx c;
	struct bctx b;
	capn_ptr st;
	int rc = -1;
	int off;

	memset(&c, 0, sizeof c);
	memset(&b, 0, sizeof b);
	b.json = json;
	c.err = err;
	b.err = err;
	if (err) {
		err->message[0] = '\0';
		err->offset = -1;
	}
	if (s == NULL || seg == NULL || out == NULL || (in == NULL && len > 0)) {
		perr(&c, -1, "bad arguments");
		return -1;
	}
	if (in == NULL)
		in = "";
	c.p = in;
	c.len = len;
	if (syntax_scan(&c, json))
		return -1;
	skip_ws(&c, !json);
	off = (int) c.pos;
	st = capn_new_struct(seg, s->data_words * 8, s->pointers);
	if (st.type == CAPN_NULL) {
		berr_off(&b, off, "could not allocate the struct");
		goto done;
	}
	if (stream_one(&b, &c, s, NULL, st, 0))
		goto done;
	skip_ws(&c, !json);
	if (c.pos != c.len) {
		perr(&c, (int) c.pos, "trailing characters after the value");
		goto done;
	}
	*out = st;
	rc = 0;
done:
	free(b.seen);
	return rc;
}

int capn_dyn_from_json(const struct capn_dyn_struct *s, const char *json,
                       size_t len, struct capn_segment *seg, capn_ptr *out,
                       struct capn_dyn_error *err)
{
	return decode(s, json, len, 1, seg, out, err);
}

int capn_dyn_from_text(const struct capn_dyn_struct *s, const char *text,
                       size_t len, struct capn_segment *seg, capn_ptr *out,
                       struct capn_dyn_error *err)
{
	return decode(s, text, len, 0, seg, out, err);
}

/* This translation unit includes the plain encoder. */
#define CAPN_JSON_PLAIN_INCLUDED 1
#include "capn-json-plain.inc"
#endif /* CAPN_DYN_INCLUDED */
