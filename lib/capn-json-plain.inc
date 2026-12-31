#ifndef CAPN_JSON_PLAIN_INCLUDED
#error Include this file from capn-dyn.c so the helpers stay in one translation unit.
#endif
#include "capnp_priv.h"
#include "capn-dyn.h"

#include <math.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int capn_ptr_nonnull(const capn_ptr *p, int off, struct capn_jstate *js);

static void sb_reserve(struct sb *b, size_t n)
{
	size_t need, cap;
	char *p;

	if (b->err)
		return;
	/* len + n + 1 can wrap. A wrapped need makes the doubling loop
	 * run until cap itself wraps to 0 and then never stop. */
	if (n > SIZE_MAX - 1 || b->len > SIZE_MAX - 1 - n) {
		b->err = 1;
		return;
	}
	need = b->len + n + 1;
	if (need <= b->cap)
		return;
	cap = b->cap ? b->cap : (b->root ? 256 : 16);
	while (need > cap) {
		if (cap > SIZE_MAX / 2) {
			b->err = 1;
			return;
		}
		cap *= 2;
	}
	p = (char *) realloc(b->buf, cap);
	if (p == NULL) {
		b->err = 1;
		return;
	}
	b->buf = p;
	b->cap = cap;
}

static void sb_add(struct sb *b, const char *s, size_t n)
{
	sb_reserve(b, n);
	if (b->err)
		return;
	memcpy(b->buf + b->len, s, n);
	b->len += n;
	b->buf[b->len] = '\0';
}

static void sb_str(struct sb *b, const char *s)
{
	sb_add(b, s, strlen(s));
}

static void sb_spaces(struct sb *b, int n)
{
	if (n <= 0 || b->err)
		return;
	sb_reserve(b, (size_t) n);
	if (b->err)
		return;
	memset(b->buf + b->len, ' ', (size_t) n);
	b->len += (size_t) n;
	b->buf[b->len] = '\0';
}

static void sb_fmt(struct sb *b, const char *fmt, ...)
{
	char tmp[64];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(tmp, sizeof tmp, fmt, ap);
	va_end(ap);
	if (n > 0 && (size_t) n < sizeof tmp)
		sb_add(b, tmp, (size_t) n);
}

static int perr(struct pctx *c, int off, const char *fmt, ...)
{
	va_list ap;
	if (!c->failed) {
		c->failed = 1;
		if (c->err) {
			va_start(ap, fmt);
			vsnprintf(c->err->message, sizeof c->err->message, fmt, ap);
			va_end(ap);
			c->err->offset = off;
		}
	}
	return -1;
}

static struct vnode *vnew(struct pctx *c, int kind, int off)
{
	struct vnode *n = (struct vnode *) calloc(1, sizeof *n);
	if (n == NULL) {
		perr(c, off, "out of memory");
		return NULL;
	}
	n->kind = kind;
	n->off = off;
	n->chain = c->all;
	n->prev = &c->all;
	if (c->all != NULL)
		c->all->prev = &n->chain;
	c->all = n;
	return n;
}

static void pieces_free(struct piece *p, int n)
{
	int i;
	if (p == NULL)
		return;
	for (i = 0; i < n; i++)
		free(p[i].s);
	free(p);
}

static int list_elem_is_param(const struct capn_dyn_type *t)
{
	return t != NULL && t->kind == CAPN_DYN_LIST &&
	       t->elem != NULL && t->elem->kind == CAPN_DYN_PARAM;
}

static int capn_json_ann_bad(const struct capn_dyn_type *t)
{
	if (t == NULL)
		return 0;
	if (t->kind == CAPN_DYN_STRUCT && t->st != NULL && t->st->json_dup)
		return 1;
	if (t->kind == CAPN_DYN_ENUM)
		return capn_json_enum_collide(t->en);
	return 0;
}

static void capn_json_struct(struct jctx *j, const struct capn_dyn_struct *s,
                             capn_ptr *st, const struct frame *fr,
                             const struct capn_json_path *path,
                             const struct capn_json_zero *zeros)
{
	struct capn_jstate *js = j->js;
	struct key_frame kf;
	struct capn_json_path node;
	const struct capn_json_path *down = path;
	int linked = 0;
	int pushed = 0;

	/* One probe both sees a back edge and records this struct.
	 * The field walk receives that node and skips a second probe.
	 * A group shares the parent bytes and stays on the parent node. */
	if (js != NULL && st->data != NULL &&
	    (path == NULL || path->data != st->data)) {
		int rc = path_enter(js, st->data);

		if (rc > 0) {
			sb_str(j->b, "{}");
			return;
		}
		if (rc != 0) {
			j->b->err = 1;
			return;
		}
		node.data = st->data;
		node.up = path;
		down = &node;
		linked = 1;
	}
	/* path->data == st->data is the parent object, including a group.
	 * That node is already on the path. A null session adds nothing. */
	if (js != NULL && !js->plain && s->json_dup) {
		js->bad = 1;
		j->b->err = 1;
		goto leave;
	}
	/* A nested object keeps its keys out of the parent table.
	 * A flatten continuation never enters here, so the parent table stays.
	 * The name walk records a flatten field, then the frame is armed.
	 * The field walk skips that check. */
	{
		int joins = 0;
		int c = field_names_clash(js, j->b, s, &joins);

		key_open(js, &kf, joins);
		sb_str(j->b, "{");
		if (c != 0) {
			j->b->err = 1;
		} else {
			capn_ptr local = *st;

			json_fields_at(j, s, &local, fr, NULL, 1, down, zeros, 1, NULL);
		}
		sb_str(j->b, "}");
		pushed = 1;
	}
leave:
	key_leave(js, &kf, pushed, linked, st->data);
}

static struct piece capn_json_leaf(struct capn_jstate *js,
                                   const struct capn_dyn_type *t,
                                   const struct frame *fr, struct dv *v)
{
	struct sb b;
	struct jctx j;

	memset(&b, 0, sizeof b);
	memset(&j, 0, sizeof j);
	j.b = &b;
	j.js = js;
	j.colon = ": ";
	j.comma = ", ";
	json_value(&j, t, fr, v, NULL, NULL);
	return piece_from_sb(&b);
}

static void enter_struct(struct frame *nf, const struct capn_dyn_type *t,
                         const struct frame *fr)
{
	nf->scopes = t->brand ? t->brand->scopes : NULL;
	nf->n = t->brand ? t->brand->nscopes : 0;
	nf->parent = fr;
}

static void json_float(struct sb *b, double d)
{
	if (isnan(d)) {
		sb_str(b, "\"NaN\"");
	} else if (isinf(d)) {
		sb_str(b, d < 0 ? "\"-Infinity\"" : "\"Infinity\"");
	} else {
		sb_double(b, d);
	}
}

static int capn_json_failed(const struct capn_jstate *js)
{
	return js != NULL && (js->oom || js->bad);
}

static int capn_json_plain(const struct capn_jstate *js)
{
	return js != NULL && js->plain;
}

static int capn_json_plain_count(const struct capn_dyn_struct *s, capn_ptr *st,
                                 const struct capn_dyn_field *f, int active,
                                 const void *fr, struct capn_jstate *js)
{
	int kind;
	int disc0;

	if (js == NULL || !js->plain || !active || f->is_group)
		return 0;
	{
		const struct frame *ffr = (const struct frame *) fr;

		kind = resolve(&f->type, &ffr)->kind;
	}
	/* AnyPointer stays out of the object in every mode. */
	if (kind == CAPN_DYN_ANYPOINTER)
		return -1;
	if (kind != CAPN_DYN_TEXT && kind != CAPN_DYN_STRUCT &&
	    kind != CAPN_DYN_LIST && kind != CAPN_DYN_DATA)
		return 0;
	disc0 = f->discriminant == 0;
	/* A null first arm of another struct type is absent in plain mode.
	 * A set arm of another type is still one default image.
	 * A struct arm of this type stays omitted when its word is zero. */
	if (kind == CAPN_DYN_STRUCT && f->type.st != s) {
		if (disc0 && capn_json_word_zero(st, f->offset, js))
			return -1;
		return 0;
	}
	/* A text arm after the first member is null when the pointer is unset. */
	if (kind == CAPN_DYN_TEXT && !disc0)
		return 1;
	if (capn_json_word_zero(st, f->offset, js) &&
	    (kind == CAPN_DYN_TEXT || disc0))
		return -1;
	return 1;
}

static int capn_json_cycle(struct capn_jstate *js, const capn_ptr *parent,
                           const capn_ptr *child, int annotated_flatten,
                           int schema_ptrs)
{
	int hit = 0;

	/* A schema with no pointers cannot point back, including a scalar
	 * view of an ancestor's bytes. A wire section with no pointers
	 * is the same case. */
	if (schema_ptrs == 0 || child->ptrs == 0)
		return 0;
	/* A schema with a finite walk returns 0.
	 * The data match is a back edge when the schema can cycle. */
	if (js == NULL || child->data == NULL)
		return 0;
	if (child->data == parent->data)
		hit = 1;
	if (!hit && path_step(js, child->data, 0))
		hit = 1;
	if (!hit)
		return 0;
	/* The stored flag is 1 on a back edge. The encode reads that flag as a boolean and drops the document. A return of 2 means an annotated flatten re-entered a struct, and the field writer reads that 2. */
	if (js->cycle != NULL)
		*js->cycle = 1;
	js->bad = 1;
	if (annotated_flatten)
		return 2;
	return 1;
}

static int capn_json_zero_ptr(struct capn_jstate *js,
                              const struct capn_dyn_struct *s, capn_ptr *out)
{
	memset(out, 0, sizeof *out);
	if (s == NULL || js == NULL)
		return -1;
	/* A null struct reads as zero. The image has no block of its own. */
	out->type = CAPN_STRUCT;
	out->nesting_valid = 1;
	out->nesting = CAPN_NESTING_DEFAULT;
	return 0;
}

/* A null struct image records its type on the calling frame.
 * The chain names types whose default image is being written.
 * A nested null arm of one of those types writes the scalar fields and stops.
 * Hold prints its integer that way. */
static int capn_json_zero_seen(const struct capn_jstate *js,
                               const struct capn_json_zero *z, const void *s)
{
	if (js == NULL || s == NULL)
		return 1;
	for (; z != NULL; z = z->up) {
		if (z->type == s)
			return 1;
	}
	return 0;
}

/* 0 continues and the caller keeps the node.
 * 1 is a plain flatten follow: one nested object, and the caller drops the node.
 * 2 stops an annotated builder cycle. The caller drops the node. */
static int capn_json_count_enter(const capn_ptr *st, const void *fr,
                                 const struct capn_json_count *up,
                                 struct capn_json_count *node,
                                 struct capn_jstate *js, int schema_ptrs)
{
	node->data = NULL;
	node->fr = NULL;
	node->up = up;
	if (js == NULL)
		return 0;
	if (js->plain && js->count_busy)
		return 1;
	if (js->plain) {
		js->count_busy = 1;
		return 0;
	}
	/* The cycle check owns the empty-body rule.
	 * A group reuses this frame.
	 * A pointer back to an earlier struct stops. */
	if (st->data != NULL) {
		const struct capn_json_count *n;

		for (n = up; n != NULL; n = n->up) {
			capn_ptr parent;

			if (n->fr == fr || n->data == NULL || n->data != st->data)
				continue;
			memset(&parent, 0, sizeof parent);
			parent.type = CAPN_STRUCT;
			parent.data = n->data;
			if (capn_json_cycle(js, &parent, st, 1, schema_ptrs) != 0)
				return 2;
		}
	}
	node->data = st->data;
	node->fr = fr;
	return 0;
}

static int capn_json_count_leave(const struct capn_json_count *up, int n,
                                 struct capn_jstate *js)
{
	if (js != NULL && js->plain && up == NULL)
		js->count_busy = 0;
	return n;
}

static int is_pointer_kind(int kind)
{
	switch (kind) {
	case CAPN_DYN_TEXT: case CAPN_DYN_DATA: case CAPN_DYN_LIST:
	case CAPN_DYN_STRUCT: case CAPN_DYN_INTERFACE: case CAPN_DYN_ANYPOINTER:
	case CAPN_DYN_PARAM:
		return 1;
	default:
		return 0;
	}
}

/* Presence is one charged read. A text or data word that the nesting
 * budget cannot follow is absent. */
static int capn_json_ptr_present(const capn_ptr *st, int off, int kind,
                                struct capn_jstate *js)
{
	capn_ptr r;
	int cut = 0;

	if (kind != CAPN_DYN_TEXT && kind != CAPN_DYN_DATA)
		return capn_ptr_nonnull(st, off, js);
	r = json_getp(*st, off, 1, &cut, NULL, js);
	return r.type != CAPN_NULL;
}

static int
json_field_has(const struct capn_dyn_struct *s, const capn_ptr *st,
                               const struct capn_dyn_field *f, int kind,
                               struct capn_jstate *js)
{
	if (!capn_dyn_is_active(s, *st, f))
		return 0;
	/* An active union arm is already selected.
	 * A zero pointer word names an empty arm. */
	if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT &&
	    is_pointer_kind(kind) && !(kind == CAPN_DYN_STRUCT && f->is_group))
		return capn_json_ptr_present(st, (int) f->offset, kind, js);
	if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT)
		return 1;
	/* A group is present when its arm is active.
	 * The arm was selected above, so the group is present. */
	if (kind == CAPN_DYN_STRUCT && f->is_group)
		return 1;
	if (is_pointer_kind(kind))
		return capn_json_ptr_present(st, (int) f->offset, kind, js);
	return 1;
}

static int capn_json_load_word(const capn_ptr *st, unsigned off, uint64_t *w)
{
	capn_ptr p = *st;
	const char *at;

	capn_resolve(&p);
	if (p.type != CAPN_STRUCT || p.data == NULL || p.seg == NULL || p.seg->data == NULL)
		return 0;
	if (off >= p.ptrs)
		return 0;
	if ((size_t) p.datasz > p.seg->len || (size_t) off > (p.seg->len / 8u))
		return 0;
	at = p.data + p.datasz + (size_t) off * 8;
	if (at < p.seg->data || at + 8 > p.seg->data + p.seg->len)
		return 0;
	memcpy(w, at, 8);
	*w = capn_flip64(*w);
	return 1;
}

static int capn_json_word_zero(const capn_ptr *st, unsigned off,
                              struct capn_jstate *js)
{
	uint64_t w;

	if (!capn_json_load_word(st, off, &w))
		return 1;
	/* A zero word is an empty pointer.
	 * A far word whose segment is past the message is empty too.
	 * decode_err stays 1. stop tells the encoder to drop the document. */
	if (w == 0)
		return 1;
	if ((w & 3u) == 2u) {
		struct capn *c = st->seg != NULL ? st->seg->capn : NULL;

		if (c == NULL || (uint32_t) (w >> 32) >= c->segnum) {
			if (c != NULL)
				decode_err_set(c);
			if (js != NULL && js->stop < 2)
				js->stop = 2;
			return 1;
		}
	}
	return 0;
}

/* A near struct or list word still names the field when the follow is null. */
static int capn_json_near_word(const capn_ptr *st, unsigned off)
{
	uint64_t w;

	if (!capn_json_load_word(st, off, &w))
		return 0;
	return w != 0 && (w & 2u) == 0;
}

/* A struct or list pointer is present when the read is non-null.
 * A null read with decode_err set can still name an object.
 * The read resolves the pointer.
 * The public reader charges the traversal counter. */
static int capn_ptr_nonnull(const capn_ptr *p, int off, struct capn_jstate *js)
{
	capn_ptr r;

	if (p == NULL)
		return 0;
	{
		int cut = 0;

		json_take(p, off, 0, &r, NULL, NULL, 0, &cut, js);
		if (r.type != CAPN_NULL)
			return 1;
		if (cut == 1)
			return 1;
		/* The budget stopped this follow. The field is absent. */
		if (cut == 3)
			return 0;
	}
	/* A near pointer past the segment still names the field. */
	return capn_json_near_word(p, (unsigned) off);
}

/* Flatten and local names are checked by capn_json_names_once
 * while it walks the message. This file keeps the readers. */


static const char *capn_json_enum_name(const struct capn_dyn_enum *en, int i)
{
	if (en != NULL && en->json_names != NULL && en->json_names[i] != NULL)
		return en->json_names[i];
	if (en != NULL && en->names != NULL)
		return en->names[i];
	return NULL;
}

static int capn_json_enum_pick(const struct capn_dyn_enum *en, uint64_t bits,
                               int plain, const char **name)
{
	unsigned mag;
	int n;

	*name = NULL;
	if (en == NULL)
		return 0;
	if (en->n == INT_MIN)
		return 1;
	/* INT_MIN has no magnitude, so the descriptor is malformed. */
	mag = en->n < 0 ? 0u - (unsigned) en->n : (unsigned) en->n;
	n = (int) (mag & (unsigned) INT_MAX);
	if (!plain && capn_json_names_collide(en, n))
		return 1;
	if (bits < (uint64_t) n) {
		if (!plain && en->json_names != NULL && en->json_names[bits] != NULL)
			*name = en->json_names[bits];
		else if (en->names != NULL)
			*name = en->names[bits];
	}
	return 0;
}
