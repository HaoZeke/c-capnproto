/* vim: set sw=8 ts=8 sts=8 noet: */
/* capn.c
 *
 * Copyright (C) 2013 James McKaskill
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

#ifdef __GNUC__
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#include "capnp_c.h"
#include "capnp_priv.h"

#ifndef __KERNEL__
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#ifndef _MSC_VER
#include <sys/param.h>
#endif
#define capn_alloc(n) malloc(n)
#define capn_zalloc(n) calloc(1, (n))
#define capn_freemem(p) free(p)
#define capn_realloc(p, n) realloc((p), (n))
#else /* __KERNEL__ */
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/limits.h>
#define capn_alloc(n) kmalloc((n), GFP_KERNEL)
#define capn_zalloc(n) kzalloc((n), GFP_KERNEL)
#define capn_freemem(p) kfree(p)
#define capn_realloc(p, n) krealloc((p), (n), GFP_KERNEL)
#endif /* __KERNEL__ */

#define STRUCT_PTR 0
#define LIST_PTR 1
#define FAR_PTR 2
#define OTHER_PTR 3
#define DOUBLE_PTR 6

#define VOID_LIST 0
#define BIT_1_LIST 1
#define BYTE_1_LIST 2
#define BYTE_2_LIST 3
#define BYTE_4_LIST 4
#define BYTE_8_LIST 5
#define PTR_LIST 6
#define COMPOSITE_LIST 7

#define U64(val) ((uint64_t) (val))
#define I64(val) ((int64_t) (val))
#define U32(val) ((uint32_t) (val))
#define I32(val) ((int32_t) (val))
#define U16(val) ((uint16_t) (val))
#define I16(val) ((int16_t) (val))

/* capn_ptr.datasz is 19 bits. A bit-list byte count past this is not
 * stored there; the count is (len + 7) / 8. */
#define CAPN_DATASZ_MAX ((1u << 19) - 1u)
/* List element counts and struct sizes the wire can encode. */
#define CAPN_MAX_LIST_ELEMS 0x1fffffff
#define CAPN_MAX_STRUCT_WORDS 0xffff

#ifndef min
static int min(int a, int b) { return (a < b) ? a : b; }
#endif

#ifdef BYTE_ORDER
#define CAPN_LITTLE (BYTE_ORDER == LITTLE_ENDIAN)
#elif defined(__BYTE_ORDER)
#define CAPN_LITTLE (__BYTE_ORDER == __LITTLE_ENDIAN)
#else
#define CAPN_LITTLE 0
#endif

struct capn_tree *capn_tree_insert(struct capn_tree *root, struct capn_tree *n) {
	n->red = 1;
	n->link[0] = n->link[1] = NULL;

	for (;;) {
		/* parent, uncle, grandparent, great grandparent link */
		struct capn_tree *p, *u, *g, **gglink;
		int dir;

		/* Case 1: N is root */
		p = n->parent;
		if (!p) {
			n->red = 0;
			root = n;
			break;
		}

		/* Case 2: p is black */
		if (!p->red) {
			break;
		}

		g = p->parent;
		dir = (p == g->link[1]);

		/* Case 3: P and U are red, switch g to red, but must
		 * loop as G could be root or have a red parent
		 *     g    to   G
		 *    / \       / \
		 *   P   U     p   u
		 *  /         /
		 * N         N
		 */
		u = g->link[!dir];
		if (u != NULL && u->red) {
			p->red = 0;
			u->red = 0;
			g->red = 1;
			n = g;
			continue;
		}

		if (!g->parent) {
			gglink = &root;
		} else if (g->parent->link[1] == g) {
			gglink = &g->parent->link[1];
		} else {
			gglink = &g->parent->link[0];
		}

		if (dir != (n == p->link[1])) {
			/* Case 4: rotate on P, then on g
			 * here dir is /
			 *     g    to   g   to   n
			 *    / \       / \      / \
			 *   P   u     N   u    P   G
			 *  / \       / \      /|  / \
			 * 1   N     P   3    1 2 3   u
			 *    / \   / \
			 *   2   3 1   2
			 */
			struct capn_tree *two = n->link[dir];
			struct capn_tree *three = n->link[!dir];
			p->link[!dir] = two;
			g->link[dir] = three;
			n->link[dir] = p;
			n->link[!dir] = g;
			*gglink = n;
			n->parent = g->parent;
			p->parent = n;
			g->parent = n;
			if (two)
				two->parent = p;
			if (three)
				three->parent = g;
			n->red = 0;
			g->red = 1;
		} else {
			/* Case 5: rotate on g
			 * here dir is /
			 *       g   to   p
			 *      / \      / \
			 *     P   u    N   G
			 *    / \      /|  / \
			 *   N   3    1 2 3   u
			 *  / \
			 * 1   2
			 */
			struct capn_tree *three = p->link[!dir];
			g->link[dir] = three;
			p->link[!dir] = g;
			*gglink = p;
			p->parent = g->parent;
			g->parent = p;
			if (three)
				three->parent = g;
			g->red = 1;
			p->red = 0;
		}

		break;
	}

	return root;
}

void capn_append_segment(struct capn *c, struct capn_segment *s) {
	s->id = c->segnum++;
	s->capn = c;
	s->next = NULL;

	if (c->lastseg) {
		c->lastseg->next = s;
		c->lastseg->hdr.link[1] = &s->hdr;
		s->hdr.parent = &c->lastseg->hdr;
	} else {
		c->seglist = s;
		s->hdr.parent = NULL;
	}

	c->lastseg = s;
	c->segtree = capn_tree_insert(c->segtree, &s->hdr);
}

static char *new_data(struct capn *c, size_t sz, struct capn_segment **ps) {
	struct capn_segment *s;

	if (!c) {
		*ps = NULL;
		return NULL;
	}

	/* find a segment with sufficient data */
	for (s = c->seglist; s != NULL; s = s->next) {
		if (s->len <= s->cap && sz <= s->cap - s->len)
			goto end;
	}

	if (sz > (size_t) INT_MAX) {
		s = capn_using_malloc(c) ? capn_malloc_segment(sz) : NULL;
	} else {
		s = c->create ? c->create(c->user, c->segnum, (int) sz) : NULL;
	}
	if (!s) {
		*ps = NULL;
		return NULL;
	}

	capn_append_segment(c, s);
end:
	*ps = s;
	s->len += (size_t) sz;
	return s->data + s->len - (size_t) sz;
}

static struct capn_segment *lookup_segment(struct capn* c, struct capn_segment *s, uint32_t id) {
	struct capn_tree **x;
	struct capn_segment *y = NULL;

	if (s && s->id == id)
		return s;
	if (!c)
		return NULL;

	if (id < c->segnum) {
		x = &c->segtree;
		while (*x) {
			y = (struct capn_segment*) *x;
			if (id == y->id) {
				return y;
			} else if (id < y->id) {
				x = &y->hdr.link[0];
			} else {
				x = &y->hdr.link[1];
			}
		}
	} else {
		/* Otherwise `x` may be uninitialized */
		return NULL;
	}

	s = c->lookup ? c->lookup(c->user, id) : NULL;
	if (!s)
		return NULL;

	if (id < c->segnum) {
		s->id = id;
		s->capn = c;
		s->next = c->seglist;
		c->seglist = s;
		s->hdr.parent = &y->hdr;
		*x = &s->hdr;
		c->segtree = capn_tree_insert(c->segtree, &s->hdr);
	} else {
		c->segnum = id;
		capn_append_segment(c, s);
	}

	return s;
}

/* p in [s->data, s->data+s->len] and p+bytes does not exceed the
 * segment. Overflow-safe: no pointer wrap, no size_t wrap. */
static int bounds_ok(struct capn_segment *s, const char *p, size_t bytes)
{
	uintptr_t base, end, addr;

	if (!s || !s->data || !p)
		return 0;

	base = (uintptr_t) (void *) s->data;
	if (s->len > (uintptr_t) -1 - base)
		return 0;
	end = base + s->len;

	addr = (uintptr_t) (void *) p;
	if (addr < base || addr > end)
		return 0;
	if (bytes == 0)
		return 1;
	if (bytes > end - addr)
		return 0;
	return 1;
}

static int mul_size(size_t a, size_t b, size_t *out)
{
	if (b != 0 && a > (size_t) -1 / b)
		return 0;
	*out = a * b;
	return 1;
}

static int charge_traversal(struct capn *c, size_t bytes, int len)
{
	size_t add, limit, used;

	if (!c)
		return 0;

	add = bytes;
	/* Zero-size / void lists still cost one word per element. */
	if (add == 0 && len > 0) {
		if (!mul_size((size_t) len, 8, &add))
			return -1;
	}
	if (add == 0)
		return 0;

	limit = c->traversal_limit ? c->traversal_limit : CAPN_TRAVERSAL_DEFAULT;
	used = c->traversal_used;
	if (add > limit || used > limit - add)
		return -1;
	c->traversal_used = used + add;
	return 0;
}

static int session_nesting(struct capn *c)
{
	if (c && c->nesting_limit > 0)
		return c->nesting_limit;
	return CAPN_NESTING_DEFAULT;
}

static int hop_remaining(capn_ptr p)
{
	if (p.nesting_valid)
		return p.nesting;
	return p.seg ? session_nesting(p.seg->capn) : CAPN_NESTING_DEFAULT;
}

/* Advance *pd by (signed 30-bit word offset + 1) words from the
 * pointer word. Double-far uses a sentinel one word before s->data. */
static int apply_offset(struct capn_segment *s, char **pd, uint64_t val)
{
	int32_t off_words;
	int64_t rel, next;
	uintptr_t daddr, saddr;

	if (!s || !s->data || !pd || !*pd)
		return 0;

	off_words = (int32_t) ((int32_t) U32(val) >> 2);
	daddr = (uintptr_t) (void *) *pd;
	saddr = (uintptr_t) (void *) s->data;
	rel = (int64_t) daddr - (int64_t) saddr;
	next = rel + ((int64_t) off_words + 1) * 8;
	if (next < 0 || (uint64_t) next > s->len)
		return 0;
	*pd = s->data + (size_t) next;
	return 1;
}

static uint64_t lookup_double(struct capn_segment **s, char **d, uint64_t val) {
	uint64_t far, tag;
	size_t off;
	char *p;
	struct capn_segment *seg;

	if (!s || !*s) {
		if (s)
			*s = NULL;
		return 0;
	}

	off = (size_t) (U32(val) >> 3) * 8;
	seg = lookup_segment((*s)->capn, *s, U32(val >> 32));
	/* A segment of zero words is not a segment C++ will return. */
	if (!seg || seg->len == 0) {
		*s = NULL;
		return 0;
	}
	*s = seg;

	if (off > seg->len || seg->len - off < 16) {
		*s = NULL;
		return 0;
	}
	/* C++ boundsCheck of a double-far landing pad charges both words. */
	if (charge_traversal(seg->capn, 16, 0) != 0) {
		*s = NULL;
		return 0;
	}

	p = seg->data + off;
	far = capn_flip64(*(uint64_t*) p);
	tag = capn_flip64(*(uint64_t*) (p+8));

	/* Kind is the low two bits. The double-far bit sits above
	 * them, and C++ 1.4.0 accepts a landing pad that has it set. */
	if ((far & 3) != FAR_PTR) {
		*s = NULL;
		return 0;
	}

	seg = lookup_segment(seg->capn, seg, U32(far >> 32));
	/* A far into a zero-word segment is an error, not an empty object. */
	if (!seg || seg->len == 0) {
		*s = NULL;
		return 0;
	}
	*s = seg;

	/* A capability has no landing object. Its offset field must
	 * be zero, and the index stays in the high half of the tag. */
	if ((U32(tag) & 3u) == OTHER_PTR) {
		size_t foff;

		if (U32(tag) >> 2) {
			*s = NULL;
			return 0;
		}
		foff = (size_t) (U32(far) >> 3) * 8;
		*d = (foff > seg->len) ? seg->data : seg->data + foff;
		return tag;
	}

	/* Struct or list. A nonzero offset in the tag is ignored.
	 * The far target is the object's address. */
	if ((U32(tag) & 3u) > LIST_PTR) {
		*s = NULL;
		return 0;
	}

	/* -8 because far pointers reference from the start of
	 * the segment, but offsets reference the end of the
	 * pointer data. Here *d points to where an equivalent
	 * ptr would be.
	 */
	*d = seg->data - 8;
	return (tag & 0xffffffff00000000ull)
		| (U64(U32(far) >> 3) << 2)
		| (U64(U32(tag) & 3u));
}

static uint64_t lookup_far(struct capn_segment **s, char **d, uint64_t val) {
	size_t off;
	struct capn_segment *seg;

	if (!s || !*s) {
		if (s)
			*s = NULL;
		return 0;
	}

	off = (size_t) (U32(val) >> 3) * 8;
	seg = lookup_segment((*s)->capn, *s, U32(val >> 32));
	/* A zero-word segment is absent, the way C++ reports it. */
	if (!seg || seg->len == 0) {
		*s = NULL;
		return 0;
	}
	*s = seg;

	if (off > seg->len || seg->len - off < 8) {
		*s = NULL;
		return 0;
	}
	/* C++ boundsCheck of a single-far landing pad charges that word. */
	if (charge_traversal(seg->capn, 8, 0) != 0) {
		*s = NULL;
		return 0;
	}

	*d = seg->data + off;
	return capn_flip64(*(uint64_t*)*d);
}

/* rem is remaining hops including this one. rem==0 rejects a non-null word.
 * rem<0 skips the nesting check (copy path).
 * err (OOB / budget / nesting / broken) sets decode_err. A wire-null
 * pointer word returns CAPN_NULL without taking this path. */
static capn_ptr read_ptr(struct capn_segment *s, char *d, int rem) {
	capn_ptr ret = {CAPN_NULL};
	uint64_t val;
	size_t nbytes = 0;
	struct capn *c = s ? s->capn : NULL;
	/* A far landing on a zero word is an empty struct. The word is
	 * zero because the offset and the sizes are zero, so the type
	 * has to come from the fact that a far was followed. */
	int from_far = 0;
	/* The root word is charged twice, which is the whole cost of a
	 * capability that lives in that word. A capability somewhere
	 * else still pays for its own word. */
	int charged_root_word = 0;

	if (!s || !bounds_ok(s, d, 8))
		goto err;

	/* C++ charges the root pointer once: getRootInternal checks the
	 * word, then PointerReader::getRoot checks it again. Later lists
	 * do not pay that pair. A single void list of 8388607 is one
	 * word over the default limit. 8388606 still fits. */
	if (s->id == 0 && d == s->data) {
		if (charge_traversal(c, 16, 0) != 0)
			goto err;
		charged_root_word = 1;
	}

	val = capn_flip64(*(uint64_t*) d);
	/* C++ returns the default for a null word before it checks the
	 * nesting limit. */
	if (val == 0)
		return ret;
	if (rem == 0)
		goto err;

	switch (val&7) {
	case FAR_PTR:
		val = lookup_far(&s, &d, val);
		if (!s)
			goto err;
		from_far = 1;
		charged_root_word = 0;
		ret.has_ptr_tag = (U32(val) >> 2) == 0;
		break;
	case DOUBLE_PTR:
		val = lookup_double(&s, &d, val);
		if (!s)
			goto err;
		from_far = 1;
		charged_root_word = 0;
		break;
	}

	/* Capability / other pointer: A=3. No landing object.
	 * B (bits 2-31) must be 0; C (high 32) is the table index.
	 * The index is not a list length and is not a size. A root
	 * capability was already charged two words. Any other
	 * capability pays for its own word and nothing more. */
	if ((val & 3) == OTHER_PTR) {
		if ((U32(val) >> 2) != 0)
			goto err;
		if (!charged_root_word && charge_traversal(s->capn, 8, 0) != 0)
			goto err;
		ret.type = CAPN_INTERFACE;
		ret.len = 0;
		ret.cap_idx = U32(val >> 32);
		ret.seg = s;
		ret.data = d;
		if (rem > 0) {
			ret.nesting_valid = 1;
			ret.nesting = rem - 1;
		}
		return ret;
	}

	if (!apply_offset(s, &d, val)) {
		/* A zero-size object has no bytes to read. C++ clamps an
		 * offset past the segment to the end, where a zero-length
		 * object is in range. An object with bytes stays rejected.
		 * A void list is zero-size at any count. An empty list of
		 * any element size is too. A composite list still has a tag. */
		int zero = 0;
		if ((val & 3) == STRUCT_PTR && U32(val >> 32) == 0)
			zero = 1;
		else if ((val & 3) == LIST_PTR) {
			unsigned es = (unsigned) ((val >> 32) & 7);
			if (es == VOID_LIST)
				zero = 1;
			else if (es != COMPOSITE_LIST && (val >> 35) == 0)
				zero = 1;
		}
		if (zero)
			d = s->data + s->len;
		else
			goto err;
	}

	switch (val & 3) {
	case STRUCT_PTR:
		ret.type = (val || from_far) ? CAPN_STRUCT : CAPN_NULL;
		ret.datasz = U32(U16(val >> 32)) * 8;
		ret.ptrs = U32(U16(val >> 48));
		if ((size_t) ret.datasz > (size_t) -1 - 8u * (size_t) ret.ptrs)
			goto err;
		nbytes = (size_t) ret.datasz + 8u * (size_t) ret.ptrs;
		break;

	case LIST_PTR:
		ret.type = CAPN_LIST;
		ret.len = (int) (val >> 35);
		if (ret.len < 0)
			goto err;

		switch ((val >> 32) & 7) {
		case VOID_LIST:
			/* No bytes on the wire. The element count is charged
			 * below, one word each, and nowhere else. */
			nbytes = 0;
			break;
		case BIT_1_LIST:
			ret.type = CAPN_BIT_LIST;
			nbytes = ((size_t) ret.len + 7) / 8;
			/* A count the wire can carry may not fit in datasz.
			 * Leave datasz 0 and size the object from len. */
			if (nbytes <= (size_t) CAPN_DATASZ_MAX)
				ret.datasz = (unsigned) nbytes;
			/* C++ boundsCheck rounds the bit count up to words. */
			if (nbytes > (size_t) -1 - 7)
				goto err;
			nbytes = (nbytes + 7) & ~(size_t) 7;
			break;
		case BYTE_1_LIST:
			ret.datasz = 1;
			if (!mul_size((size_t) ret.len, 1, &nbytes))
				goto err;
			if (nbytes > (size_t) -1 - 7)
				goto err;
			nbytes = (nbytes + 7) & ~(size_t) 7;
			break;
		case BYTE_2_LIST:
			ret.datasz = 2;
			if (!mul_size((size_t) ret.len, 2, &nbytes))
				goto err;
			if (nbytes > (size_t) -1 - 7)
				goto err;
			nbytes = (nbytes + 7) & ~(size_t) 7;
			break;
		case BYTE_4_LIST:
			ret.datasz = 4;
			if (!mul_size((size_t) ret.len, 4, &nbytes))
				goto err;
			if (nbytes > (size_t) -1 - 7)
				goto err;
			nbytes = (nbytes + 7) & ~(size_t) 7;
			break;
		case BYTE_8_LIST:
			ret.datasz = 8;
			if (!mul_size((size_t) ret.len, 8, &nbytes))
				goto err;
			break;
		case PTR_LIST:
			ret.type = CAPN_PTR_LIST;
			if (!mul_size((size_t) ret.len, 8, &nbytes))
				goto err;
			break;
		case COMPOSITE_LIST: {
			size_t words, stride, total;
			uint64_t tag;

			if (!mul_size((size_t) ret.len, 8, &words))
				goto err;
			if (!bounds_ok(s, d, 8))
				goto err;

			tag = capn_flip64(*(uint64_t*) d);
			/* The tag is shaped like a struct pointer: its offset
			 * field is the element count. A list, far, or other
			 * tag is not a list C++ 1.4.0 will read. */
			if ((tag & 3) != STRUCT_PTR)
				goto err;
			d += 8;
			if (!bounds_ok(s, d, words))
				goto err;

			ret.datasz = U32(U16(tag >> 32)) * 8;
			ret.ptrs = U32(U16(tag >> 48));
			/* Element count is 29 bits. Bit 31 is not part of it. */
			ret.len = (int) ((U32(tag) >> 2) & 0x1fffffffu);
			ret.is_composite_list = 1;
			if (ret.len < 0)
				goto err;

			if ((size_t) ret.datasz > (size_t) -1 - 8u * (size_t) ret.ptrs)
				goto err;
			stride = (size_t) ret.datasz + 8u * (size_t) ret.ptrs;
			if (!mul_size(stride, (size_t) ret.len, &total))
				goto err;
			/* C++ accepts trailing padding: actualSize <= wordCount. */
			if (total > words)
				goto err;
			/* A zero stride still costs one word per element.
			 * The tag and the claimed body are charged here.
			 * The element words are charged below, because
			 * nbytes stays zero and is not a bounds size. */
			if (stride == 0) {
				/* boundsCheck charges the body and the tag.
				 * The element count is charged below. */
				size_t extra = words + 8;
				if (extra < words)
					goto err;
				if (charge_traversal(s->capn, extra, 0) != 0)
					goto err;
				nbytes = 0;
			} else {
				/* The pointer has moved past the tag, so the
				 * body check stays `words` bytes. The tag is
				 * still one word of the traversal budget. */
				if (charge_traversal(s->capn, 8, 0) != 0)
					goto err;
				nbytes = words;
			}
			break;
		}
		default:
			goto err;
		}
		break;

	default:
		goto err;
	}

	if (!bounds_ok(s, d, nbytes))
		goto err;

	if (charge_traversal(s->capn, nbytes, ret.len) != 0)
		goto err;

	ret.data = d;
	ret.seg = s;
	if (rem > 0) {
		ret.nesting_valid = 1;
		ret.nesting = rem - 1;
	}
	return ret;
err:
	if (c)
		c->decode_err = 1;
	memset(&ret, 0, sizeof(ret));
	return ret;
}

/* First data word of a struct pointer, or NULL. minsz is bytes.
 * read_ptr checks A=0 and converts C (words) to datasz (bytes). */
static char *struct_ptr(struct capn_segment *s, char *d, int minsz) {
	capn_ptr p;

	if (!s)
		return NULL;

	p = read_ptr(s, d, -1);
	if (p.type != CAPN_STRUCT || !p.data)
		return NULL;
	if (minsz > 0 && p.datasz < minsz)
		return NULL;
	return p.data;
}

void capn_resolve(capn_ptr *p) {
	if (p->type == CAPN_FAR_POINTER) {
		*p = read_ptr(p->seg, p->data, hop_remaining(*p));
	}
}

static void schema_mismatch(capn_ptr *p) {
	capn_ptr null = {CAPN_NULL};
	if (p->seg && p->seg->capn)
		p->seg->capn->decode_err = 1;
	null.seg = p->seg;
	*p = null;
}

void capn_resolve_struct(capn_ptr *p) {
	capn_resolve(p);
	if (p->type != CAPN_NULL && p->type != CAPN_STRUCT)
		schema_mismatch(p);
}

/* layout.c++ WireHelpers::readCapabilityPointer. A null word is a
 * null capability. A struct or list in that slot is a schema mismatch. */
void capn_resolve_interface(capn_ptr *p) {
	capn_resolve(p);
	if (p->type != CAPN_NULL && p->type != CAPN_INTERFACE)
		schema_mismatch(p);
}

void capn_resolve_struct_list(capn_ptr *p) {
	capn_resolve(p);
	switch (p->type) {
	case CAPN_NULL:
	case CAPN_LIST:
	case CAPN_PTR_LIST:
		break;
	default:
		schema_mismatch(p);
	}
}

/* readListPointer in C++ 1.4.0 layout.c++, for a list of `elem`. */
static int list_mismatch(const capn_ptr *p, int elem)
{
	static const unsigned char bits[] = {0, 1, 8, 16, 32, 64, 0};
	unsigned need;

	if (elem < CAPN_ELEM_VOID || elem > CAPN_ELEM_POINTER)
		return 0;
	need = bits[elem];
	switch (p->type) {
	case CAPN_NULL:
		return 0;
	case CAPN_BIT_LIST:
		return elem != CAPN_ELEM_BIT;
	case CAPN_PTR_LIST:
		return need != 0;
	case CAPN_LIST:
		if (p->is_composite_list) {
			if (elem == CAPN_ELEM_BIT)
				return 1;
			if (elem == CAPN_ELEM_POINTER)
				return p->ptrs == 0;
			return need != 0 && p->datasz == 0;
		}
		if (elem == CAPN_ELEM_POINTER)
			return 1;
		return 8u * p->datasz < need;
	default:
		return 1;
	}
}

void capn_resolve_list(capn_ptr *p, int elem) {
	capn_resolve(p);
	if (list_mismatch(p, elem))
		schema_mismatch(p);
}

#define CAPN_V_EMPTY 0
#define CAPN_V_PATH 1
#define CAPN_V_DONE 2

/* Key is (seg, data, type, is_composite_list, len, datasz, ptrs).
 * Composite List(T) decode sets data to element 0, so (seg, data)
 * alone aliases the list and T[0]. An empty list and a longer list
 * can share a start address, and the size keeps them apart. */
struct capn_vslot {
	struct capn_segment *seg;
	char *data;
	unsigned type;
	unsigned is_composite_list;
	int len;
	unsigned datasz;
	unsigned ptrs;
	unsigned state;
};

struct capn_vset {
	struct capn_vslot *tab;
	size_t cap;
	size_t n;
};

struct capn_frame {
	capn_ptr p;
	int idx;
	int nchild;
};

static size_t vhash(struct capn_segment *s, char *d, unsigned type,
		    unsigned is_comp, int len, unsigned datasz, unsigned ptrs)
{
	uintptr_t a = (uintptr_t) (void *) s;
	uintptr_t b = (uintptr_t) (void *) d;
	/* uint64_t, so a 32-bit uintptr_t is not shifted by its width. */
	uint64_t t = (uint64_t) type + ((uint64_t) is_comp << 8)
		+ ((uint64_t) (unsigned) len << 16)
		+ ((uint64_t) datasz << 32)
		+ ((uint64_t) ptrs << 40);
	return (size_t) ((a * (uintptr_t) 11400714819323198485ull)
			 ^ (b * (uintptr_t) 14029467366897019727ull)
			 ^ ((uintptr_t) t * (uintptr_t) 1609587929392839161ull));
}

static int vset_init(struct capn_vset *vs)
{
	vs->cap = 64;
	vs->n = 0;
	vs->tab = (struct capn_vslot *) capn_zalloc(vs->cap * sizeof(*vs->tab));
	return vs->tab ? 0 : -1;
}

static void vset_free(struct capn_vset *vs)
{
	capn_freemem(vs->tab);
	vs->tab = NULL;
	vs->cap = 0;
	vs->n = 0;
}

static struct capn_vslot *vset_find(struct capn_vset *vs, struct capn_segment *s,
				    char *d, unsigned type, unsigned is_comp,
				    int len, unsigned datasz, unsigned ptrs,
				    int insert)
{
	size_t mask, i;

	if (!vs->tab || vs->cap == 0)
		return NULL;
	mask = vs->cap - 1;
	i = vhash(s, d, type, is_comp, len, datasz, ptrs) & mask;
	for (;;) {
		struct capn_vslot *sl = &vs->tab[i];
		if (sl->state == CAPN_V_EMPTY)
			return insert ? sl : NULL;
		if (sl->seg == s && sl->data == d && sl->type == type
		    && sl->is_composite_list == is_comp
		    && sl->len == len && sl->datasz == datasz
		    && sl->ptrs == ptrs)
			return sl;
		i = (i + 1) & mask;
	}
}

static int vset_grow(struct capn_vset *vs)
{
	struct capn_vslot *old = vs->tab;
	size_t oldcap = vs->cap, i, oldn = vs->n;

	vs->cap *= 2;
	vs->tab = (struct capn_vslot *) capn_zalloc(vs->cap * sizeof(*vs->tab));
	if (!vs->tab) {
		vs->tab = old;
		vs->cap = oldcap;
		return -1;
	}
	vs->n = 0;
	for (i = 0; i < oldcap; i++) {
		if (old[i].state != CAPN_V_EMPTY) {
			struct capn_vslot *sl = vset_find(vs, old[i].seg, old[i].data,
							  old[i].type,
							  old[i].is_composite_list,
							  old[i].len, old[i].datasz,
							  old[i].ptrs, 1);
			if (!sl) {
				capn_freemem(vs->tab);
				vs->tab = old;
				vs->cap = oldcap;
				vs->n = oldn;
				return -1;
			}
			*sl = old[i];
			vs->n++;
		}
	}
	capn_freemem(old);
	return 0;
}

/* -1 cycle/oom, 0 newly visiting, 1 already done, 2 skip (null). */
static int vset_enter(struct capn_vset *vs, capn_ptr p)
{
	struct capn_vslot *sl;

	if (p.type == CAPN_NULL || !p.data || !p.seg)
		return 2;
	/* An empty struct occupies no bytes. Its start can sit on the
	 * parent word, and that is not a cycle. */
	if (p.type == CAPN_STRUCT && p.datasz == 0 && p.ptrs == 0)
		return 0;
	if (vs->n * 3 > vs->cap * 2) {
		if (vset_grow(vs))
			return -1;
	}
	sl = vset_find(vs, p.seg, p.data, p.type, p.is_composite_list,
		       p.len, p.datasz, p.ptrs, 1);
	if (!sl)
		return -1;
	if (sl->state == CAPN_V_PATH)
		return -1;
	if (sl->state == CAPN_V_DONE)
		return 1;
	sl->seg = p.seg;
	sl->data = p.data;
	sl->type = p.type;
	sl->is_composite_list = p.is_composite_list;
	sl->len = p.len;
	sl->datasz = p.datasz;
	sl->ptrs = p.ptrs;
	sl->state = CAPN_V_PATH;
	vs->n++;
	return 0;
}

static void vset_leave(struct capn_vset *vs, capn_ptr p)
{
	struct capn_vslot *sl;

	if (p.type == CAPN_NULL || !p.data || !p.seg)
		return;
	sl = vset_find(vs, p.seg, p.data, p.type, p.is_composite_list,
		       p.len, p.datasz, p.ptrs, 0);
	if (sl)
		sl->state = CAPN_V_DONE;
}

/* Like vset_enter, but a DONE object is visited again (canonical
 * form duplicates shared objects). PATH is still a cycle. */
static int vset_reenter(struct capn_vset *vs, capn_ptr p)
{
	struct capn_vslot *sl;

	if (p.type == CAPN_NULL || p.type == CAPN_INTERFACE || !p.data || !p.seg)
		return 2;
	/* An empty struct occupies no bytes. Its start can sit on the
	 * parent word, and that is not a cycle. */
	if (p.type == CAPN_STRUCT && p.datasz == 0 && p.ptrs == 0)
		return 0;
	if (vs->n * 3 > vs->cap * 2) {
		if (vset_grow(vs))
			return -1;
	}
	sl = vset_find(vs, p.seg, p.data, p.type, p.is_composite_list,
		       p.len, p.datasz, p.ptrs, 1);
	if (!sl)
		return -1;
	if (sl->state == CAPN_V_PATH)
		return -1;
	if (sl->state == CAPN_V_EMPTY) {
		sl->seg = p.seg;
		sl->data = p.data;
		sl->type = p.type;
		sl->is_composite_list = p.is_composite_list;
		sl->len = p.len;
		sl->datasz = p.datasz;
		sl->ptrs = p.ptrs;
		vs->n++;
	}
	sl->state = CAPN_V_PATH;
	return 0;
}

static int object_nchild(capn_ptr p)
{
	switch (p.type) {
	case CAPN_STRUCT:
		return (int) p.ptrs;
	case CAPN_PTR_LIST:
		return p.len;
	case CAPN_LIST:
		if (p.ptrs > 0 && p.len > 0) {
			if (p.len > INT_MAX / (int) p.ptrs)
				return -1;
			return p.len * (int) p.ptrs;
		}
		return 0;
	default:
		return 0;
	}
}

static int child_slot(capn_ptr p, int idx, struct capn_segment **s, char **d)
{
	switch (p.type) {
	case CAPN_STRUCT:
		*s = p.seg;
		*d = p.data + p.datasz + 8 * idx;
		return 0;
	case CAPN_PTR_LIST:
		*s = p.seg;
		*d = p.data + 8 * idx;
		return 0;
	case CAPN_LIST: {
		int mem, poff;
		if (p.ptrs <= 0)
			return -1;
		mem = idx / (int) p.ptrs;
		poff = idx % (int) p.ptrs;
		*s = p.seg;
		*d = p.data + mem * (p.datasz + 8 * (int) p.ptrs)
			+ p.datasz + 8 * poff;
		return 0;
	}
	default:
		return -1;
	}
}

static int ptr_word_null(struct capn_segment *s, char *d)
{
	if (!s || !bounds_ok(s, d, 8))
		return -1;
	return capn_flip64(*(uint64_t *) d) == 0;
}

/* A far or double-far whose target segment has no words. Following
 * it fails. Walking the message does not, because the pointer has
 * not been followed yet. */
static int pointer_far_into_empty(struct capn_segment *s, const char *d)
{
	uint64_t val, far;
	uint32_t id;
	size_t off, at;
	struct capn_segment *t, *t2;
	const char *p;

	if (!s || !d || !s->data || s->len < 8)
		return 0;
	at = (size_t) (d - s->data);
	if (d < s->data || at > s->len || s->len - at < 8)
		return 0;
	val = capn_flip64(*(const uint64_t *) d);
	if ((val & 3) != FAR_PTR)
		return 0;
	id = U32(val >> 32);
	t = lookup_segment(s->capn, s, id);
	if (t && t->len == 0)
		return 1;
	if ((val & 4) == 0 || !t)
		return 0;
	off = (size_t) (U32(val) >> 3) * 8;
	if (off > t->len || t->len - off < 16)
		return 0;
	p = t->data + off;
	far = capn_flip64(*(const uint64_t *) p);
	if ((far & 3) != FAR_PTR)
		return 0;
	t2 = lookup_segment(t->capn, t, U32(far >> 32));
	return t2 != NULL && t2->len == 0;
}

int capn_validate(struct capn *c)
{
	size_t saved;
	int rc = -1, limit, nchild, isnull, rem, ent;
	struct capn_vset vs;
	struct capn_frame *stack = NULL;
	size_t sp = 0, sc = 0;
	capn_ptr root, first, child;
	struct capn_segment *s;
	char *d;

	if (!c)
		return -1;
	saved = c->traversal_used;
	memset(&vs, 0, sizeof(vs));
	limit = session_nesting(c);

	/* A wire segment whose first segment cannot hold a pointer has
	 * no root. A builder segment is larger than the bytes written
	 * so far, and a null root there is still a valid message. */
	s = lookup_segment(c, NULL, 0);
	if (s && s->cap == s->len && s->len < 8) {
		rc = -1;
		goto done;
	}

	root = capn_root(c);
	if (!root.seg || !root.data) {
		rc = 0;
		goto done;
	}

	isnull = ptr_word_null(root.seg, root.data);
	if (isnull < 0)
		goto done;
	if (pointer_far_into_empty(root.seg, root.data))
		goto done;
	if (isnull) {
		rc = 0;
		goto done;
	}

	first = read_ptr(root.seg, root.data, limit);
	if (first.type == CAPN_NULL)
		goto done;

	if (vset_init(&vs))
		goto done;

	nchild = object_nchild(first);
	if (nchild < 0)
		goto done;

	sc = 64;
	stack = (struct capn_frame *) capn_alloc(sc * sizeof(*stack));
	if (!stack)
		goto done;
	if (vset_enter(&vs, first) != 0)
		goto done;
	stack[0].p = first;
	stack[0].idx = 0;
	stack[0].nchild = nchild;
	sp = 1;

	while (sp) {
		struct capn_frame *f = &stack[sp - 1];

		if (f->idx >= f->nchild) {
			vset_leave(&vs, f->p);
			sp--;
			continue;
		}

		if (child_slot(f->p, f->idx, &s, &d))
			goto done;
		f->idx++;

		isnull = ptr_word_null(s, d);
		if (isnull < 0)
			goto done;
		if (pointer_far_into_empty(s, d))
			goto done;
		if (isnull)
			continue;

		rem = hop_remaining(f->p);
		child = read_ptr(s, d, rem);
		if (child.type == CAPN_NULL)
			goto done;

		ent = vset_enter(&vs, child);
		if (ent < 0)
			goto done;
		if (ent > 0)
			continue;

		if ((int) sp >= limit)
			goto done;

		if (sp == sc) {
			size_t nsc = sc * 2;
			struct capn_frame *ns;

			ns = (struct capn_frame *) capn_alloc(nsc * sizeof(*ns));
			if (!ns)
				goto done;
			memcpy(ns, stack, sc * sizeof(*ns));
			capn_freemem(stack);
			stack = ns;
			sc = nsc;
		}
		nchild = object_nchild(child);
		if (nchild < 0)
			goto done;
		stack[sp].p = child;
		stack[sp].idx = 0;
		stack[sp].nchild = nchild;
		sp++;
	}

	rc = 0;
done:
	c->traversal_used = saved;
	capn_freemem(stack);
	vset_free(&vs);
	return rc;
}

int capn_ok(const struct capn *c)
{
	return c != NULL && c->decode_err == 0;
}

void capn_clear_err(struct capn *c)
{
	if (c)
		c->decode_err = 0;
}

capn_ptr capn_getp(capn_ptr p, int off, int resolve) {
	capn_ptr ret = {CAPN_FAR_POINTER};
	int rem;

	ret.seg = p.seg;

	capn_resolve(&p);
	rem = hop_remaining(p);

	if (off < 0)
		goto err;

	switch (p.type) {
	case CAPN_LIST:
		/* Return an inner pointer */
		if (off < p.len) {
			capn_ptr inner = {CAPN_STRUCT};
			/* C++ `getStructElement` spends a nesting level. */
			if (p.is_composite_list) {
				if (rem == 0)
					goto err;
				rem--;
			}
			inner.is_list_member = 1;
			inner.data = p.data + off * (p.datasz + 8*p.ptrs);
			inner.seg = p.seg;
			inner.datasz = p.datasz;
			inner.ptrs = p.ptrs;
			inner.nesting_valid = 1;
			inner.nesting = rem;
			return inner;
		} else {
			goto err;
		}

	case CAPN_BIT_LIST: {
		/* Inner 1-bit view. data points at the containing byte;
		 * ptrs is the bit within that byte. Not a pointer. */
		int bit;
		capn_ptr inner = {CAPN_BIT_LIST};
		if (off < 0 || off >= p.len || !p.data)
			goto err;
		bit = off + (int) p.ptrs;
		inner.is_list_member = 1;
		inner.seg = p.seg;
		inner.data = p.data + (bit >> 3);
		inner.datasz = 1;
		inner.len = 1;
		inner.ptrs = (unsigned) (bit & 7);
		inner.nesting_valid = 1;
		inner.nesting = rem;
		return inner;
	}

	case CAPN_STRUCT:
		if (off >= p.ptrs) {
			goto err;
		}
		ret.data = p.data + p.datasz + 8*off;
		break;

	case CAPN_PTR_LIST:
		if (off >= p.len) {
			goto err;
		}
		if (!resolve) {
			/* List(Struct) upgrade: C=6 is 0 data words + 1
			 * pointer per element (encoding.html). get_Foo uses
			 * resolve=0 then read_Foo. List(Text) / List(Data) /
			 * List(AnyPointer) use resolve=1 and keep chasing. */
			capn_ptr inner = {CAPN_STRUCT};
			inner.is_list_member = 1;
			inner.data = p.data + 8 * off;
			inner.seg = p.seg;
			inner.datasz = 0;
			inner.ptrs = 1;
			inner.nesting_valid = 1;
			inner.nesting = rem;
			return inner;
		}
		ret.data = p.data + 8*off;
		break;

	default:
		goto err;
	}

	ret.nesting_valid = 1;
	ret.nesting = rem;
	if (resolve) {
		ret = read_ptr(ret.seg, ret.data, rem);
	}

	return ret;

err:
	memset(&p, 0, sizeof(p));
	return p;
}

/* 30-bit signed pointer offset, in words. */
#define CAPN_PTR_OFF_MIN_WORDS (-(int64_t)(1 << 29))
#define CAPN_PTR_OFF_MAX_WORDS ((int64_t)(1 << 29) - 1)

static int write_ptr_tag(char *d, capn_ptr p, int64_t off) {
	if (p.type == CAPN_INTERFACE) {
		/* A=3, B=0, C = capability table index (p.cap_idx). */
		uint64_t cap = OTHER_PTR | (U64(p.cap_idx) << 32);
		*(uint64_t*) d = capn_flip64(cap);
		return 0;
	}

	/*
	lsb                      struct pointer                       msb
	+-+-----------------------------+---------------+---------------+
	|A|             B               |       C       |       D       |
	+-+-----------------------------+---------------+---------------+

	A (2 bits) = 0, to indicate that this is a struct pointer.
	B (30 bits) = Offset, in words, from the end of the pointer to the
		start of the struct's data section.  Signed.
	C (16 bits) = Size of the struct's data section, in words.
	D (16 bits) = Size of the struct's pointer section, in words.

	For B we can't simply left-shift by 2 bits since C11 6.5.7.4
	https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf
	says we can get undefined behavior when the left-shift exceeds
	the signed integer (ie. values run into the sign bit). The
	ASAN detector will rightly complain. So we do two's complement
	manually, and check bounds, to stay within unsigned arithmetic.

	off is the byte offset (typically pdata - d - 8). It is int64_t so a
	ptrdiff_t on LP64 is not truncated to int before the 30-bit check.
	On overflow the destination is left unwritten and -1 is returned.
	*/
	const int64_t off_words = off / 8;
	uint64_t val;

	if (off_words < CAPN_PTR_OFF_MIN_WORDS || off_words > CAPN_PTR_OFF_MAX_WORDS)
		return -1;

	if (off_words < 0) {
		uint32_t twos = 1u + ~(U32((uint64_t)(-off_words)) << 2);
		val = U64(twos);
	} else {
		val = U64(U32((uint64_t)off_words) << 2);
	}

	switch (p.type) {
	case CAPN_STRUCT:
		if ((p.datasz / 8) > CAPN_MAX_STRUCT_WORDS || p.ptrs > CAPN_MAX_STRUCT_WORDS)
			return -1;
		val |= STRUCT_PTR | (U64(p.datasz/8) << 32) | (U64(p.ptrs) << 48);
		break;

	case CAPN_LIST:
		if (p.len < 0 || (uint32_t) p.len > CAPN_MAX_LIST_ELEMS)
			return -1;
		if (p.is_composite_list) {
			uint64_t dw = (uint64_t) p.datasz / 8u;
			uint64_t pw = p.ptrs;
			uint64_t words;

			if (dw > CAPN_MAX_STRUCT_WORDS || pw > CAPN_MAX_STRUCT_WORDS)
				return -1;
			if (dw + pw != 0 &&
			    (uint64_t) p.len > (uint64_t) CAPN_MAX_LIST_ELEMS / (dw + pw))
				return -1;
			words = (uint64_t) p.len * (dw + pw);
			if (words > (uint64_t) CAPN_MAX_LIST_ELEMS)
				return -1;
			val |= LIST_PTR | (U64(COMPOSITE_LIST) << 32) | (words << 35);
		} else {
			val |= LIST_PTR | (U64(p.len) << 35);

			switch (p.datasz) {
			case 8:
				val |= (U64(BYTE_8_LIST) << 32);
				break;
			case 4:
				val |= (U64(BYTE_4_LIST) << 32);
				break;
			case 2:
				val |= (U64(BYTE_2_LIST) << 32);
				break;
			case 1:
				val |= (U64(BYTE_1_LIST) << 32);
				break;
			case 0:
				val |= (U64(VOID_LIST) << 32);
				break;
			}
		}
		break;

	case CAPN_BIT_LIST:
		if (p.len < 0 || (uint32_t) p.len > CAPN_MAX_LIST_ELEMS)
			return -1;
		val |= LIST_PTR | (U64(BIT_1_LIST) << 32) | (U64(p.len) << 35);
		break;

	case CAPN_PTR_LIST:
		if (p.len < 0 || (uint32_t) p.len > CAPN_MAX_LIST_ELEMS)
			return -1;
		val |= LIST_PTR | (U64(PTR_LIST) << 32) | (U64(p.len) << 35);
		break;

	default:
		val = 0;
		break;
	}

	*(uint64_t*) d = capn_flip64(val);
	return 0;
}

static void write_far_ptr(char *d, struct capn_segment *s, char *tgt) {
	*(uint64_t*) d = capn_flip64(FAR_PTR | U64(tgt - s->data) | (U64(s->id) << 32));
}

static void write_double_far(char *d, struct capn_segment *s, char *tgt) {
	*(uint64_t*) d = capn_flip64(DOUBLE_PTR | U64(tgt - s->data) | (U64(s->id) << 32));
}

#define NEED_TO_COPY 1

static int write_ptr(struct capn_segment *s, char *d, capn_ptr p) {
	/* note p.seg can be NULL if its a ptr to static data */
	char *pdata;

	/* Capability pointers have no object; the whole value is the tag. */
	if (p.type == CAPN_INTERFACE)
		return write_ptr_tag(d, p, 0);

	/* CAPN_NULL or data == NULL encode as a null pointer (all-zero).
	 * Zero-init C structs (`= {0}` / memset) omit optional pointer
	 * fields. Return before any arithmetic on p.data: a zero offset
	 * from a null pointer is undefined.
	 * A STRUCT with datasz==0 && ptrs==0 and allocated data
	 * is a real empty struct: A=0 B=-1 C=D=0 (0xFFFFFFFC). Offset 0
	 * with C=D=0 is indistinguishable from null. */
	if (p.type == CAPN_NULL || p.data == NULL)
		return write_ptr_tag(d, p, 0);

	pdata = p.data - 8*p.is_composite_list;

	if (p.type == CAPN_STRUCT && p.datasz == 0 && p.ptrs == 0) {
		return write_ptr_tag(d, p, -8);

	} else if (!p.seg || p.seg->capn != s->capn || p.is_list_member) {
		return NEED_TO_COPY;
	}

	pdata = p.data - 8*p.is_composite_list;
	if (p.seg == s) {
		return write_ptr_tag(d, p, pdata - d - 8);

	} else if (p.has_ptr_tag) {
		/* By lucky chance, the data has a tag in front
		 * of it. This happens when new_object had to move
		 * the data to a new segment. */
		write_far_ptr(d, p.seg, pdata-8);
		return 0;

	} else if (p.seg->len + 8 <= p.seg->cap) {
		/* The target segment has enough room for tag */
		char *t = p.seg->data + p.seg->len;
		if (write_ptr_tag(t, p, pdata - t - 8))
			return -1;
		write_far_ptr(d, p.seg, t);
		p.seg->len += 8;
		return 0;

	} else {
		/* have to allocate room for a double far
		 * pointer */
		char *t;

		if (s->len + 16 <= s->cap) {
			/* Try and allocate in the src segment
			 * first. This should improve lookup on
			 * read. */
			t = s->data + s->len;
			s->len += 16;
		} else {
			t = new_data(s->capn, 16, &s);
			if (!t) return -1;
		}

		write_far_ptr(t, p.seg, pdata);
		if (write_ptr_tag(t+8, p, 0))
			return -1;
		write_double_far(d, s, t);
		return 0;
	}
}

struct copy {
	struct capn_tree hdr;
	struct capn_ptr to, from;
	char *fbegin, *fend;
};

static capn_ptr new_clone(struct capn_segment *s, capn_ptr p) {
	switch (p.type) {
	case CAPN_STRUCT:
		return capn_new_struct(s, p.datasz, p.ptrs);
	case CAPN_PTR_LIST:
		return capn_new_ptr_list(s, p.len);
	case CAPN_BIT_LIST:
		return capn_new_list1(s, p.len).p;
	case CAPN_LIST:
		if (p.is_composite_list)
			return capn_new_struct_list(s, p.len, p.datasz, p.ptrs);
		return capn_new_list(s, p.len, p.datasz, p.ptrs);
	case CAPN_INTERFACE: {
		capn_ptr n = capn_new_interface(s, p.datasz, p.ptrs);
		n.cap_idx = p.cap_idx;
		return n;
	}
	default:
		return p;
	}
}

static int is_ptr_equal(const struct capn_ptr *a, const struct capn_ptr *b) {
	return a->data == b->data
		&& a->type == b->type
		&& a->len == b->len
		&& a->datasz == b->datasz
		&& a->ptrs == b->ptrs
		&& a->cap_idx == b->cap_idx;
}

/* Bytes from data to the end of the segment allocation.
 * (size_t)-1 when the segment is unknown, so a logical size is kept. */
static size_t seg_room(const struct capn_segment *seg, const char *data)
{
	uintptr_t base, addr, limit;
	size_t span;

	if (!seg || !seg->data || !data)
		return (size_t) -1;
	base = (uintptr_t) (void *) seg->data;
	addr = (uintptr_t) (void *) data;
	if (addr < base)
		return 0;
	span = seg->cap > seg->len ? seg->cap : seg->len;
	if (span > (uintptr_t) -1 - base)
		return 0;
	limit = base + span;
	if (addr > limit)
		return 0;
	return (size_t) (limit - addr);
}

/* Byte length of a bit list. datasz holds it when it fits in 19 bits.
 * A smaller non-zero datasz is a truncated count and is the real
 * allocation. Otherwise the length is (len + 7) / 8, clamped to the
 * bytes the segment actually holds. */
static size_t bit_list_nbytes(const capn_ptr *p)
{
	size_t logical, room;

	if (!p || !p->data)
		return 0;
	if (p->is_list_member)
		return 1;
	if (p->len <= 0)
		return 0;
	logical = ((size_t) p->len + 7u) / 8u;
	if (p->datasz != 0 && (size_t) p->datasz < logical)
		logical = (size_t) p->datasz;
	room = seg_room(p->seg, p->data);
	if (room != (size_t) -1 && room < logical)
		logical = room;
	return logical;
}

/* Shrink sz so off..off+sz, in units of stride, stays inside the segment.
 * Returns -1 when the start is already outside. */
static int clamp_span(const capn_ptr *p, int off, int sz, size_t stride, int *out)
{
	size_t start, span, room;

	if (sz < 0 || off < 0)
		return -1;
	if (stride == 0 || sz == 0) {
		*out = sz;
		return 0;
	}
	if (!mul_size((size_t) off, stride, &start) ||
	    !mul_size((size_t) sz, stride, &span))
		return -1;
	room = seg_room(p->seg, p->data);
	if (room == (size_t) -1) {
		*out = sz;
		return 0;
	}
	if (start > room)
		return -1;
	if (span > room - start)
		sz = (int) ((room - start) / stride);
	*out = sz;
	return 0;
}

static int data_size(struct capn_ptr p) {
	size_t n, stride;

	switch (p.type) {
	case CAPN_BIT_LIST:
		n = bit_list_nbytes(&p);
		break;
	case CAPN_PTR_LIST:
		if (p.len < 0 || !mul_size((size_t) p.len, 8, &n))
			return 0;
		break;
	case CAPN_STRUCT:
		if (!mul_size((size_t) p.ptrs, 8, &n) || n > (size_t) -1 - p.datasz)
			return 0;
		n += p.datasz;
		break;
	case CAPN_LIST:
		if (p.len < 0 || !mul_size((size_t) p.ptrs, 8, &stride) ||
		    stride > (size_t) -1 - p.datasz)
			return 0;
		stride += p.datasz;
		if (!mul_size(stride, (size_t) p.len, &n))
			return 0;
		if (p.is_composite_list) {
			if (n > (size_t) -1 - 8)
				return 0;
			n += 8;
		}
		break;
	default:
		return 0;
	}
	/* A size past signed int, or a product that does not fit, is
	 * zero here. Develop does the same. The copy uses the list
	 * length, so this is not a cap on the object.
	 */
	return n > (size_t) INT_MAX ? 0 : (int) n;
}

static int dup_busy_hit(struct capn *c, const struct capn_ptr *f)
{
	int i;

	if (!c || !c->dup_copy)
		return 0;
	for (i = 0; i < c->dup_nbusy; i++) {
		if (c->dup_busy[i].data == f->data &&
		    c->dup_busy[i].type == f->type &&
		    c->dup_busy[i].len == f->len &&
		    c->dup_busy[i].datasz == (int) f->datasz &&
		    c->dup_busy[i].ptrs == (int) f->ptrs)
			return 1;
	}
	return 0;
}

static int dup_busy_grow(struct capn *c)
{
	int cap, limit;
	struct capn_dup_key *busy;
	int *at;

	if (!c || !c->dup_copy)
		return -1;
	limit = session_nesting(c);
	if (c->dup_nbusy >= limit)
		return -1;
	cap = c->dup_cap ? c->dup_cap : CAPN_NESTING_DEFAULT;
	while (cap <= c->dup_nbusy && cap < limit) {
		if (cap > INT_MAX / 2) {
			cap = limit;
			break;
		}
		cap *= 2;
	}
	if (cap > limit)
		cap = limit;
	if (cap <= c->dup_nbusy ||
	    (size_t) cap > (size_t) -1 / sizeof(*busy) ||
	    (size_t) cap > (size_t) -1 / sizeof(*at))
		return -1;
	busy = (struct capn_dup_key *) capn_realloc(
		c->dup_busy, (size_t) cap * sizeof(*busy));
	if (!busy)
		return -1;
	c->dup_busy = busy;
	at = (int *) capn_realloc(c->dup_at, (size_t) cap * sizeof(*at));
	if (!at)
		return -1;
	c->dup_at = at;
	c->dup_cap = cap;
	return 0;
}

static void dup_unwind(struct capn *c, int depth)
{
	if (!c || !c->dup_copy)
		return;
	while (c->dup_nbusy > 0 && c->dup_at[c->dup_nbusy - 1] >= depth)
		c->dup_nbusy--;
}

static int copy_ptr(struct capn_segment *seg, char *data, struct capn_ptr *t, struct capn_ptr *f, int *dep, int fresh, int primed) {
	struct capn *c = seg->capn;
	struct copy *cp = NULL;
	struct capn_tree **xcp = NULL;
	/* A capability has no object. Subtracting from a null data
	 * pointer is undefined even when the offset is zero. */
	char *fbegin = NULL;
	char *fend = NULL;
	if (f->data) {
		fbegin = f->data - 8 * f->is_composite_list;
		fend = fbegin + data_size(*f);
	}
	int zero_sized = (fend == fbegin)
		|| (f->type == CAPN_BIT_LIST && f->is_list_member);
	int dep0 = *dep;
	int grew = 0;
	capn_ptr saved = *f;

	/* C++ starts at nestingLimit 64 and refuses the next pointer.
	 * A struct chain of 64 is copied. A 65th pointer is not. */
	if (f->nesting_valid && f->nesting <= 0)
		return -1;

	/* We always copy list members as it would otherwise be an
	 * overlapped pointer (the data is owned by the enclosing list).
	 * We do not bother with the overlapped lookup for zero sized
	 * structures/lists as they never overlap. Nor do we add them to
	 * the copy list as there is no data to be shared by multiple
	 * pointers.
	 *
	 * A duplicating copy (flat re-encode) skips the alias tree. A
	 * second pointer to the same object is copied again. A pointer
	 * back to an object still being copied is a cycle.
	 */

	/* fresh: this overwrite already zeroed the old object. Copy into
	 * new space and do not consult capn->copy. A later set of the
	 * same source must not alias the copy this set just made. */
	if (!fresh && c && c->dup_copy) {
		if (f->type == CAPN_INTERFACE)
			return -1;
		if (dup_busy_hit(c, f))
			return -1;
		goto dup_clone;
	}

	if (!fresh)
		xcp = &c->copy;
	while (!fresh && *xcp && !zero_sized) {
		cp = (struct copy*) *xcp;
		if (fend <= cp->fbegin) {
			xcp = &cp->hdr.link[0];
		} else if (cp->fend <= fbegin) {
			xcp = &cp->hdr.link[1];
		} else if (is_ptr_equal(f, &cp->from)) {
			/* we already have a copy so just point to that */
			return write_ptr(seg, data, cp->to);
		} else {
			/* pointer to overlapped data */
			return -1;
		}
	}

	/* no copy found - have to create a new copy */
dup_clone:
	/* primed: the caller created this object, then cleared the old
	 * one, so a shared child is already zero when its bytes are copied. */
	if (!primed)
		*t = new_clone(seg, *f);
	if (f->type != CAPN_NULL && f->type != CAPN_INTERFACE && !t->data)
		return -1;

	if (write_ptr(seg, data, *t))
		return -1;

	/* add the copy to the copy tree so we can look for overlapping
	 * source pointers and handle recursive structures */
	if (!fresh && !zero_sized && !(c && c->dup_copy)) {
		struct copy *n;
		struct capn_segment *cs = c->copylist;

		/* need to allocate a struct copy */
		if (!cs || cs->len + (int)sizeof(*n) > cs->cap) {
			cs = c->create_local ? c->create_local(c->user, sizeof(*n)) : NULL;
			if (!cs) {
				/* can't allocate a copy structure */
				return -1;
			}
			cs->next = c->copylist;
			c->copylist = cs;
		}

		n = (struct copy*) (cs->data + cs->len);
		cs->len += sizeof(*n);

		n->from = *f;
		n->to = *t;
		n->fbegin = fbegin;
		n->fend = fend;

		*xcp = &n->hdr;
		n->hdr.parent = cp ? &cp->hdr : NULL;

		c->copy = capn_tree_insert(c->copy, &n->hdr);
	}

	/* minimize the number of types the main copy routine has to
	 * deal with to just CAPN_LIST and CAPN_PTR_LIST. ptr list only
	 * needs t->type, t->len, t->data, t->seg, f->data, f->seg to
	 * be valid */
	switch (t->type) {
	case CAPN_STRUCT:
		if (t->datasz) {
			memcpy(t->data, f->data, t->datasz);
			t->data += t->datasz;
			f->data += t->datasz;
		}
		if (t->ptrs) {
			t->type = CAPN_PTR_LIST;
			t->len = t->ptrs;
			(*dep)++;
			grew = 1;
		}
		goto copy_done;

	case CAPN_BIT_LIST:
		if (f->is_list_member) {
			capn_list1 fl;
			fl.p = *f;
			t->data[0] = (char) (capn_get1(fl, 0) ? 1 : 0);
			return 0;
		} else {
			size_t n = bit_list_nbytes(t);
			size_t fn = bit_list_nbytes(f);
			if (fn < n)
				n = fn;
			if (n && t->data && f->data)
				memcpy(t->data, f->data, n);
			/* Unused bits in the last byte are zero in canonical
			 * form and in a C++ copy. */
			if (t->data && t->len > 0 && (t->len & 7)) {
				size_t whole = (size_t) t->len / 8u;
				uint8_t keep = (uint8_t) ((1u << (t->len & 7)) - 1u);
				if (whole < n)
					t->data[whole] = (char) ((uint8_t) t->data[whole] & keep);
			}
		}
		goto copy_done;

	case CAPN_LIST:
		if (!t->len) {
			/* empty list - nothing to copy */
		} else if (t->ptrs && t->datasz) {
			(*dep)++;
			grew = 1;
		} else if (t->datasz) {
			size_t nbytes, tr, fr;
			if (t->len < 0 ||
			    !mul_size((size_t) t->len, (size_t) t->datasz, &nbytes))
				return -1;
			tr = seg_room(t->seg, t->data);
			fr = seg_room(f->seg, f->data);
			if (tr != (size_t) -1 && nbytes > tr)
				nbytes = tr;
			if (fr != (size_t) -1 && nbytes > fr)
				nbytes = fr;
			if (nbytes && t->data && f->data)
				memcpy(t->data, f->data, nbytes);
		} else if (t->ptrs) {
			size_t nptr;
			if (t->len < 0 ||
			    !mul_size((size_t) t->len, (size_t) t->ptrs, &nptr) ||
			    nptr > (size_t) INT_MAX)
				return -1;
			t->type = CAPN_PTR_LIST;
			t->len = (int) nptr;
			(*dep)++;
			grew = 1;
		}
		goto copy_done;

	case CAPN_PTR_LIST:
		if (t->len) {
			(*dep)++;
			grew = 1;
		}
		goto copy_done;

	case CAPN_INTERFACE:
		goto copy_done;

	default:
		return -1;
	}
copy_done:
	if (!fresh && grew && c && c->dup_copy) {
		if (c->dup_nbusy >= c->dup_cap && dup_busy_grow(c))
			return -1;
		c->dup_busy[c->dup_nbusy].data = saved.data;
		c->dup_busy[c->dup_nbusy].type = saved.type;
		c->dup_busy[c->dup_nbusy].len = saved.len;
		c->dup_busy[c->dup_nbusy].datasz = (int) saved.datasz;
		c->dup_busy[c->dup_nbusy].ptrs = (int) saved.ptrs;
		c->dup_at[c->dup_nbusy] = dep0;
		c->dup_nbusy++;
	}
	return 0;
}

/* One loop clears every pointer.
 * A child finishes before its parent body is cleared.
 * The root word stays for the caller.
 * A failure returns at once. Bytes already stored stay zero.
 * The first frame chunk and the path table share one heap block.
 * That block is reserved before the first store.
 * A path entry is the address of a live word.
 * The frame records the table slot of its own entry.
 * Popping that frame clears the slot with one store.
 * Insert and removal follow the frame stack, so the table has no stale keys.
 * The first chunk keeps a sentinel, so the next frame is one past the top.
 * The table starts at 64 slots and doubles when the next key would pass half.
 * Growth at that half gives 32 live keys a new table of 128 slots.
 * That is four slots for each of those keys.
 * The grown table is cleared two words from each end.
 * A frame is written when it is opened.
 * A leaf object is zeroed in place.
 * A frame is opened only when the object contains pointer words.
 */

struct zfr {
	struct capn_segment *s;
	char *w;
	char *body;
	uint32_t datasz;
	uint32_t ptrs;
	uint32_t count;
	uint32_t slot;
	uint32_t kind;
	uint32_t hslot;
};

struct zchunk {
	struct zchunk *prev;
	struct zchunk *next;
	uint32_t cap;
	struct zfr fr[];
};

struct zst {
	struct zchunk *head;
	struct zchunk *cur;
	struct zfr *top;
	struct zfr *base;
	struct zfr *lim;
	void *block;
	/* Set when the pointer being cleared is the first word and its
	 * body starts outside the segment. A non-null replacement may
	 * still store the new pointer. A null clear returns -1 and does
	 * not clear that word.
	 */
	int outside;
};

struct zent {
	uintptr_t w;
};

struct zhash {
	struct zent *e;
	uint32_t cap;
	uint32_t used;
	int own;
};

enum {
	ZK_STRUCT = 1,
	ZK_PTRS = 2,
	ZK_COMP = 3,
	ZK_PAD = 4
};

enum {
	Z_FRAMES0 = 16,
	Z_TABLE0 = 64
};

enum {
	ZD_RESUME = 0,
	ZD_DECODE = 1,
	ZD_STRUCT = 2,
	ZD_PTRS = 3,
	ZD_COMP = 4,
	ZD_CLEAR = 5
};

static uint64_t zc_load(const char *p)
{
	uint64_t x;

	memcpy(&x, p, 8);
	return capn_flip64(x);
}

static int zseg_ok(struct capn_segment *s)
{
	if (!s || s->len / 8u > 0x1fffffffu || s->len > (size_t) INT64_MAX)
		return 0;
	return 1;
}

static int zfit(struct capn_segment *s, const char *p, size_t n)
{
	uintptr_t base, end, addr;

	if (!n)
		return 1;
	base = (uintptr_t) (void *) s->data;
	end = base + s->len;
	/* A wrapped end is a length that does not fit in the address space. */
	if (end < base)
		return 0;
	addr = (uintptr_t) (void *) p;
	if (addr < base || addr > end || n > end - addr)
		return 0;
	return 1;
}

/* The first eight words are stored in order. Later groups store two
 * words at each end of the remaining groups. Callers share this one
 * clear.
 */
static void zwords(uint64_t *w, uint32_t nw)
{
	if (nw >= 8u) {
		w[0] = 0;
		w[1] = 0;
		w[2] = 0;
		w[3] = 0;
		w[4] = 0;
		w[5] = 0;
		w[6] = 0;
		w[7] = 0;
		w += 8;
		nw -= 8u;
		/* Later groups store two words from each end.
		 * The leftover words of this body stay below.
		 */
		if (nw >= 8u) {
			uint64_t *b = w;
			uint64_t *end = w + (nw & ~7u);

			do {
				b[0] = 0;
				b[1] = 0;
				end[-1] = 0;
				end[-2] = 0;
				b += 2;
				end -= 2;
			} while (b != end);
			w += nw & ~7u;
			nw &= 7u;
		}
	}
	/* The remainder is what is left after groups of eight.
	 * Four, then two, then one cover every remainder.
	 */
	if (nw & 4u) {
		w[0] = 0;
		w[1] = 0;
		w[2] = 0;
		w[3] = 0;
		w += 4;
	}
	if (nw & 2u) {
		w[0] = 0;
		w[1] = 0;
		w += 2;
	}
	if (nw & 1u)
		w[0] = 0;
}

/* The grown path table. Each step stores two words at the front and
 * two at the back. The count is a multiple of eight, so the two ends
 * meet.
 */
static void zmore(uint64_t *w, uint32_t nw)
{
	uint64_t *end = w + nw;

	do {
		w[0] = 0;
		w[1] = 0;
		end[-1] = 0;
		end[-2] = 0;
		w += 2;
		end -= 2;
	} while (w != end);
}

static int znear(struct capn_segment *s, char *w, uint64_t val, char **body)
{
	int32_t off;
	int64_t rel, next;

	*body = NULL;
	off = (int32_t) U32(val) >> 2;
	rel = (int64_t) (uintptr_t) w - (int64_t) (uintptr_t) s->data;
	next = rel + ((int64_t) off + 1) * 8;
	if (next < 0 || (uint64_t) next > s->len)
		return 0;
	*body = s->data + (size_t) next;
	return 1;
}

static struct zchunk *zchunk_new(uint32_t cap)
{
	size_t bytes;
	struct zchunk *c;

	if (!cap)
		return NULL;
	if (sizeof(struct zfr) >
	    (SIZE_MAX - sizeof(struct zchunk)) / (size_t) cap)
		return NULL;
	bytes = sizeof(struct zchunk) + (size_t) cap * sizeof(struct zfr);
	c = (struct zchunk *) capn_alloc(bytes);
	if (!c)
		return NULL;
	c->prev = NULL;
	c->next = NULL;
	c->cap = cap;
	return c;
}

static uint32_t zhome(uintptr_t key, uint32_t mask)
{
	uint64_t m = ((uint64_t) key >> 3) * 0x9E3779B185EBCA87ull;

	return (uint32_t) (m >> 32) & mask;
}

static int zplace(struct zhash *h, struct zfr *f)
{
	uintptr_t key = (uintptr_t) f->w;
	uint32_t mask = h->cap - 1u;
	uint32_t i = zhome(key, mask);

	/* Half load leaves an empty slot, so the probe needs no counter.
	 * Live keys are at most half the table, so a taken run is at most that.
	 * The probe ends within that half, plus one step.
	 */
	for (;;) {
		if (!h->e[i].w) {
			h->e[i].w = key;
			h->used++;
			f->hslot = i + 1u;
			return 0;
		}
		if (h->e[i].w == key)
			return 1;
		i = (i + 1u) & mask;
	}
}

/* Only zgrow calls this. Frames are visited from the oldest chunk.
 * The first chunk's slot 0 is the sentinel, so the live range starts
 * one past it.
 */
static int zreinsert(struct zhash *h, struct zst *k)
{
	struct zchunk *c;

	for (c = k->head; c; c = c->next) {
		struct zfr *begin = (c == k->head) ? c->fr + 1 : c->fr;
		struct zfr *end = (c == k->cur) ? k->top + 1 : begin + c->cap;
		struct zfr *f;

		for (f = begin; f < end; f++) {
			uintptr_t key;
			uint32_t mask, i;

			/* A frame that is not placed yet has no table slot.
			 * The probe below is the same one zplace uses.
			 */
			if (!f->hslot)
				continue;
			key = (uintptr_t) f->w;
			mask = h->cap - 1u;
			i = zhome(key, mask);
			if (h->e[i].w) {
				do {
					if (h->e[i].w == key)
						return -1;
					i = (i + 1u) & mask;
				} while (h->e[i].w);
			}
			h->e[i].w = key;
			h->used++;
			f->hslot = i + 1u;
		}
		if (c == k->cur)
			break;
	}
	return 0;
}

static int zgrow(struct zhash *h, struct zst *k)
{
	uint32_t need;
	struct zent *neu, *old;
	uint32_t oldcap, oldused;
	int oldown;
	size_t bytes;

	/* The caller grows when the live count has reached half.
	 * Doubling restores that half. A wider search cannot run.
	 */
	if (h->cap > UINT32_MAX / 2u)
		return -1;
	need = h->cap * 2u;
	if (sizeof *neu > SIZE_MAX / (size_t) need)
		return -1;
	bytes = (size_t) need * sizeof *neu;
	neu = (struct zent *) capn_alloc(bytes);
	if (!neu)
		return -1;
	/* The new table is a whole number of eight-word groups. */
	zmore((uint64_t *) (void *) neu, (uint32_t) (bytes >> 3));
	old = h->e;
	oldcap = h->cap;
	oldused = h->used;
	oldown = h->own;
	h->e = neu;
	h->cap = need;
	h->used = 0;
	h->own = 1;
	if (zreinsert(h, k)) {
		capn_freemem(neu);
		h->e = old;
		h->cap = oldcap;
		h->used = oldused;
		h->own = oldown;
		return -1;
	}
	if (oldown)
		capn_freemem(old);
	return 0;
}

static void zfocus(struct zst *k)
{
	if (k->cur == k->head)
		k->base = k->cur->fr + 1;
	else
		k->base = k->cur->fr;
	k->lim = k->base + k->cur->cap;
}

static int znewchunk(struct zst *k)
{
	uint32_t cap;
	struct zchunk *c;

	if (k->cur->cap > UINT32_MAX / 2u)
		return -1;
	cap = k->cur->cap * 2u;
	c = zchunk_new(cap);
	if (!c)
		return -1;
	c->prev = k->cur;
	k->cur->next = c;
	k->cur = c;
	zfocus(k);
	return 0;
}

static int zpush_grow(struct zst *k)
{
	if (k->cur->next) {
		k->cur = k->cur->next;
		zfocus(k);
		return 0;
	}
	return znewchunk(k);
}

static int zpad_ok(struct capn_segment *s, uint64_t val, size_t need,
		struct capn_segment **ps, char **pad)
{
	size_t off;
	struct capn_segment *seg;

	if (!s || !s->capn)
		return 0;
	off = (size_t) (U32(val) >> 3) * 8u;
	seg = lookup_segment(s->capn, s, U32(val >> 32));
	/* A missing segment is a different failure from a pad that
	 * does not fit in a segment that is present.
	 */
	if (!seg)
		return 0;
	if (off > seg->len || seg->len - off < need)
		return -1;
	*ps = seg;
	*pad = seg->data + off;
	return 1;
}

static size_t zprim_bytes(unsigned es, uint32_t count)
{
	size_t n = 0;

	if (!count || es == VOID_LIST)
		return 0;
	if (es == BIT_1_LIST)
		n = ((size_t) count + 7u) / 8u;
	else if (es == BYTE_1_LIST)
		n = count;
	else if (es == BYTE_2_LIST)
		n = (size_t) count * 2u;
	else if (es == BYTE_4_LIST)
		n = (size_t) count * 4u;
	else if (es == BYTE_8_LIST)
		return (size_t) count * 8u;
	else
		return 0;
	if (n > (size_t) -1 - 7u)
		return 0;
	return (n + 7u) & ~(size_t) 7u;
}

static int zcomp_body(struct capn_segment *s, char *body, uint64_t val,
		uint32_t *el, uint32_t *datasz, uint32_t *ptrs,
		size_t *stride, size_t *total)
{
	uint64_t tag;
	uint32_t count = (uint32_t) (val >> 35);
	size_t words;

	*total = 0;
	if (!mul_size((size_t) count, 8u, &words))
		return -1;
	/* -2 is a tag that does not fit. The caller reports outside
	 * for a root near list and fails a nested list.
	 */
	if (!zfit(s, body, 8))
		return -2;
	tag = zc_load(body);
	if ((tag & 3) != STRUCT_PTR)
		return -1;
	*el = (U32(tag) >> 2) & 0x1fffffffu;
	*datasz = (uint32_t) U16(tag >> 32) * 8u;
	*ptrs = U16(tag >> 48);
	*stride = (size_t) *datasz + 8u * (size_t) *ptrs;
	if (!mul_size(*stride, (size_t) *el, total))
		return -1;
	if (*total > (size_t) -1 - 8u)
		return -1;
	if (*stride / 8u &&
	    ((size_t) *el > (size_t) -1 / (*stride / 8u) ||
	     (size_t) *el * (*stride / 8u) > 0x1fffffffu - 1u))
		return -1;
	if (*total && !zfit(s, body + 8, *total))
		return -1;
	if (*total > words)
		return 1;
	return 0;
}

/* The one slot of a one-pointer struct is left when develop leaves it.
 * count is 0 on a struct frame. It is set to 1 only when the slot walk
 * returned success because a far pad is past the end of a present
 * segment or a composite tag overruns the list.
 */
static void zmark_leave(struct zst *k)
{
	if (k->top < k->base)
		return;
	if (k->top->kind == ZK_STRUCT && k->top->ptrs == 1)
		k->top->count = 1;
}

/* The stored tag names a different body. Check that the new span
 * fits, and return the words to clear. A failed fit returns all ones.
 * count is 1 only when a one-pointer slot walk recorded a far pad
 * or a composite overrun. That pointer word stays.
 */
static uint32_t zrefit(struct zfr *f, uint32_t hi)
{
	uint32_t ndat = (uint32_t) U16(hi) * 8u;
	uint32_t nptr = (uint32_t) U16(hi >> 16);
	size_t nb = (size_t) ndat + 8u * (size_t) nptr;

	if (!zfit(f->s, f->body, nb))
		return (uint32_t) -1;
	if (nptr == 1u && f->count)
		nb = ndat;
	return (uint32_t) (nb >> 3);
}

static int zslot(struct zst *k, struct zfr **out)
{
	struct zfr *slot = k->top + 1;

	if (slot == k->lim) {
		if (zpush_grow(k))
			return -1;
		slot = k->base;
	}
	*out = slot;
	return 0;
}

/* Open one far or list frame. The low byte is the kind. A set high
 * byte places the frame. The struct chain does not call this.
 */
static struct zfr *zopen_frame(struct zhash *h, struct zst *k,
		struct capn_segment *s, char *w, char *body, unsigned desc)
{
	struct zfr *f;
	unsigned kind = desc & 0xffu;

	if (zslot(k, &f))
		return NULL;
	f->s = s;
	f->w = w;
	f->body = body;
	f->slot = 0;
	f->kind = kind;
	f->hslot = 0;
	k->top = f;
	if ((desc & 0x100u) == 0)
		return f;
	if (h->used >= h->cap / 2u) {
		if (zgrow(h, k))
			return NULL;
	}
	if (zplace(h, f))
		return NULL;
	return f;
}

/* Near structs in one segment. Each struct is pushed and hashed
 * before its pointer slots are followed. The slot loop walks every
 * pointer count. A struct slot stays here. Any other live pointer
 * returns 1 so the caller decodes that word. 0 leaves finished
 * struct frames for the caller to pop. 2 means the root body is
 * outside the segment. 3 hands a data body back to the caller, and
 * the word count is in val. -1 fails the walk before a struct body
 * is stored.
 */
static int zchain(struct zst *k, struct zhash *h, struct capn_segment **sp,
		char **wp, uint64_t *vp)
{
	struct capn_segment *s = *sp;
	char *w = *wp;
	char *data = s->data;
	size_t len = s->len;
	uint64_t val = *vp;
	struct zfr *f;
	char *body, *slot;
	uint64_t sv;
	uint32_t datasz, ptrs;
	size_t n;
	int32_t off;
	int64_t rel, next;
	int badend;
	uintptr_t key;
	uint32_t mask, i, room;
	struct zent *ht;

	badend = !data || (uintptr_t) (void *) data > (uintptr_t) -1 - len;
	/* The segment does not move inside this walk. A bad end fails
	 * before any struct body is stored. The root reports outside.
	 */
	if (badend) {
		if (k->top < k->base) {
			k->outside = 1;
			return 2;
		}
		return -1;
	}
	/* Inserts until the table is half full. Growth restores the half.
	 * The mask and the table pointer stay in this walk until growth.
	 */
	room = h->cap / 2u - h->used;
	mask = h->cap - 1u;
	ht = h->e;
descend:
	/* A zero-size tag has no body. */
	if (U32(val >> 32) == 0)
		return 0;
	datasz = (uint32_t) U16(val >> 32) * 8u;
	ptrs = U16(val >> 48);
	n = (size_t) datasz + 8u * (size_t) ptrs;
	off = (int32_t) U32(val) >> 2;
	rel = (int64_t) (uintptr_t) w - (int64_t) (uintptr_t) data;
	next = rel + ((int64_t) off + 1) * 8;
	/* The segment length fits in a signed offset, so a negative
	 * next is above that length. The body has to end inside it.
	 */
	if ((uint64_t) next > len || n > len - (uint64_t) next) {
		/* The struct body starts outside the segment. Only the
		 * first pointer word reports that. A nested struct
		 * still fails.
		 */
		if (k->top < k->base) {
			k->outside = 1;
			return 2;
		}
		return -1;
	}
	body = data + (size_t) next;
	/* No pointer words means the body is data. The same group clear
	 * covers every length, including one word.
	 */
	if (!ptrs) {
		/* The caller clears this data body, then resumes. */
		if (!n)
			return 0;
		*wp = body;
		*vp = (uint64_t) (n >> 3);
		return 3;
	}
	f = k->top + 1;
	if (f == k->lim) {
		if (zpush_grow(k))
			return -1;
		f = k->base;
	}
	f->s = s;
	f->w = w;
	f->body = body;
	f->datasz = datasz;
	f->ptrs = ptrs;
	f->count = 0;
	/* The first slot is consumed below, so the cursor starts at 1. */
	f->slot = 1;
	f->kind = ZK_STRUCT;
	/* Growth reinserts placed frames. This frame is not placed yet. */
	f->hslot = 0;
	k->top = f;
	if (room == 0) {
		if (zgrow(h, k))
			return -1;
		room = h->cap / 2u - h->used;
		mask = h->cap - 1u;
		ht = h->e;
	}
	/* Half load leaves an empty slot. The same key is a cycle.
	 * The cycle key is this pointer word.
	 */
	key = (uintptr_t) w;
	i = zhome(key, mask);
	if (ht[i].w) {
		do {
			if (ht[i].w == key)
				return -1;
			i = (i + 1u) & mask;
		} while (ht[i].w);
	}
	ht[i].w = key;
	h->used++;
	f->hslot = i + 1u;
	room--;
	/* The first pointer slot is the word after the data. */
	slot = body + datasz;
	sv = zc_load(slot);
	if (sv) {
		/* Low two bits are the pointer kind. A struct continues. */
		if ((sv & 3) == STRUCT_PTR) {
			w = slot;
			val = sv;
			goto descend;
		}
		*sp = s;
		*wp = slot;
		*vp = sv;
		return 1;
	}
	/* The first slot was null. The caller's slot loop walks the rest. */
	return 0;
}

/* Far, pad, and list decode. The struct slot loop stays in zrun. */
static int zdecode_other(struct zst *k, struct zhash *h,
		struct capn_segment **sp, char **wp, uint64_t val,
		uint32_t *np)
{
	struct capn_segment *s = *sp;
	char *w = *wp;
	struct zfr *f;
	struct capn_segment *qs, *bs, *padseg;
	char *body, *pad, *qp;
	uint64_t far, ltag;
	uint32_t datasz, ptrs, el, count;
	size_t n, off, stride, total;
	unsigned es;
	int known, past, pok;

	known = 0;
	body = NULL;
	past = 0;
	if ((val & 3) == FAR_PTR) {
		if (val & 4) {
			/* A pad past the end of a present segment names
			 * no object. Develop returns before that pad.
			 * The pointer word is cleared by the caller.
			 * A missing segment still fails.
			 */
			pok = zpad_ok(s, val, 16, &padseg, &pad);
			if (pok < 0) {
				zmark_leave(k);
				return ZD_RESUME;
			}
			if (!pok)
				return -1;
			far = zc_load(pad);
			ltag = zc_load(pad + 8);
			/* A landing word that is not a far pointer names no
			 * object. A zero word is that case. Develop returns
			 * before the body. The pad frame clears the pad, and
			 * the root clear follows. The tag is not a body.
			 */
			if ((far & 3) != FAR_PTR) {
				bs = padseg;
				past = 1;
			} else {
				off = (size_t) (U32(far) >> 3) * 8u;
				bs = lookup_segment(padseg->capn, padseg,
					U32(far >> 32));
				/* body is data plus the offset when data is
				 * present and the offset is inside the
				 * segment. An offset at the length, or past
				 * it, leaves body null when data is present.
				 * A length of 0 with a null pointer stays
				 * null. A length of 0 with a pointer is at
				 * the end for offset 0 and for every later
				 * offset. That path does not read those bytes.
				 */
				if (!bs || !zseg_ok(bs) || (bs->len && !bs->data))
					return -1;
				if (bs->data && off < bs->len)
					body = bs->data + off;
				else {
					body = NULL;
					if (bs->data)
						past = 1;
				}
				if ((ltag & 3) != STRUCT_PTR &&
				    (ltag & 3) != LIST_PTR)
					return -1;
			}
			if (!zseg_ok(bs) || (bs->len && !bs->data))
				return -1;
			f = zopen_frame(h, k, s, w, pad, ZK_PAD | 0x100u);
			if (!f)
				return -1;
			f->datasz = 16;
			s = bs;
			w = pad + 8;
			val = ltag;
			known = 1;
			/* The pad frame is on the stack. An offset at
			 * the length or past it skips the fit check.
			 * The pop clears the pad, and the root clear
			 * follows. The bytes at that offset stay.
			 */
			if (past)
				return ZD_RESUME;
			if ((val & 3) == STRUCT_PTR)
				goto dbl_struct;
			goto list_body;
		}
		pok = zpad_ok(s, val, 8, &qs, &qp);
		if (pok < 0) {
			zmark_leave(k);
			return ZD_RESUME;
		}
		if (!pok || !zseg_ok(qs) || !qs->data)
			return -1;
		f = zopen_frame(h, k, s, w, qp, ZK_PAD | 0x100u);
		if (!f)
			return -1;
		f->datasz = 8;
		*sp = qs;
		*wp = qp;
		return ZD_DECODE;
	}
list_body:
	es = (unsigned) ((val >> 32) & 7);
	count = (uint32_t) (val >> 35);
	if (!known) {
		if (!znear(s, w, val, &body)) {
			/* A void or empty list has no payload. */
			if (es == VOID_LIST ||
			    (es != COMPOSITE_LIST && !count))
				return ZD_RESUME;
			/* The list payload starts outside this segment.
			 * Only the first pointer word reports that, so a
			 * non-null replacement can still store. A null
			 * clear of that word stays a failure. A nested
			 * list still fails the walk.
			 */
			if (k->top < k->base) {
				k->outside = 1;
				return ZD_RESUME;
			}
			return -1;
		}
	}
	if (es == VOID_LIST || (es != COMPOSITE_LIST && !count))
		return ZD_RESUME;
	if (!body)
		return -1;
	if (es == COMPOSITE_LIST) {
		int cr;

		/* The composite tag is the first payload word.
		 * When that word starts at or past the end, the
		 * body is outside. Only the first pointer word
		 * reports that. A nested list still fails.
		 */
		cr = zcomp_body(s, body, val, &el, &datasz, &ptrs,
			&stride, &total);
		if (cr == -2) {
			if (!known && k->top < k->base) {
				k->outside = 1;
				return ZD_RESUME;
			}
			return -1;
		}
		if (cr < 0)
			return -1;
		if (cr == 1) {
			zmark_leave(k);
			return ZD_RESUME;
		}
		/* count is the list's words, and the tag is the first of
		 * them. A root near list reports outside and keeps that
		 * body. A nested list fails.
		 */
		if (count && !zfit(s, body, (size_t) count * 8u)) {
			if (!known && k->top < k->base) {
				k->outside = 1;
				return ZD_RESUME;
			}
			return -1;
		}
		if (!ptrs) {
			n = total + 8u;
			goto clear_body;
		}
		f = zopen_frame(h, k, s, w, body, ZK_COMP | (known ? 0u : 0x100u));
		if (!f)
			return -1;
		f->datasz = datasz;
		f->ptrs = ptrs;
		f->count = el;
		*sp = s;
		*wp = w;
		return ZD_COMP;
	}
	if (es == PTR_LIST) {
		if (!mul_size((size_t) count, 8u, &n))
			return -1;
		if (n && !zfit(s, body, n)) {
			/* The pointer list payload starts at or
			 * past the end of the segment. Only the
			 * first pointer word reports that, so a
			 * non-null replacement can still store.
			 * A null clear of that word stays a
			 * failure. A nested list still fails.
			 */
			if (!known && k->top < k->base) {
				k->outside = 1;
				return ZD_RESUME;
			}
			return -1;
		}
		f = zopen_frame(h, k, s, w, body, ZK_PTRS | (known ? 0u : 0x100u));
		if (!f)
			return -1;
		f->count = count;
		*sp = s;
		*wp = w;
		return ZD_PTRS;
	}
	n = zprim_bytes(es, count);
	/* A primitive body that does not fit is not stored. Develop
	 * leaves those bytes and still clears the pointer. A zero
	 * count already returned above.
	 */
	if (n && !zfit(s, body, n))
		n = 0;
	goto clear_body;
dbl_struct:
	if (U32(val >> 32) == 0)
		return ZD_RESUME;
	datasz = (uint32_t) U16(val >> 32) * 8u;
	ptrs = U16(val >> 48);
	n = (size_t) datasz + 8u * (size_t) ptrs;
	if (n && !zfit(s, body, n))
		return -1;
	if (!ptrs)
		goto clear_body;
	f = zopen_frame(h, k, s, w, body, ZK_STRUCT);
	if (!f)
		return -1;
	f->datasz = datasz;
	f->ptrs = ptrs;
	f->count = 0;
	*sp = s;
	*wp = w;
	return ZD_STRUCT;
clear_body:
	/* The caller clears this span, then resumes. A zero length
	 * has nothing to store.
	 */
	if (!n)
		return ZD_RESUME;
	*wp = body;
	*np = (uint32_t) (n >> 3);
	return ZD_CLEAR;
}

static int zrun(struct zst *k, struct zhash *h, struct capn_segment *s,
		char *w)
{
	struct zfr *f, *basep;
	struct zent *ht;
	char *slot, *span;
	uint64_t val, sv;
	size_t n, stride, total, slots, e, j;
	uint32_t nwords;
	int rc, pop_after;

	if (!zfit(s, w, 8))
		return -1;
	for (;;) {
decode:
		val = zc_load(w);
decode_val:
		if (!val)
			goto resume;
		switch (val & 3) {
		case FAR_PTR:
		case LIST_PTR:
			rc = zdecode_other(k, h, &s, &w, val, &nwords);
			/* A negative return and any other value fail the walk.
			 * Each known decode result has its own branch.
			 */
			if (rc == ZD_CLEAR) {
				span = w;
				pop_after = 0;
				goto clear_words;
			}
			if (rc == ZD_RESUME)
				goto resume;
			if (rc == ZD_DECODE)
				goto decode;
			if (rc == ZD_STRUCT)
				goto struct_slots;
			if (rc == ZD_PTRS)
				goto ptr_slots;
			if (rc == ZD_COMP)
				goto comp_slots;
			return -1;
		case OTHER_PTR:
			/* A capability has no body. Its word is cleared
			 * with the body that holds it, or by the store
			 * that replaces it. An unknown other pointer fails.
			 */
			if (U32(val) >> 2)
				return -1;
			goto resume;
		case STRUCT_PTR:
			rc = zchain(k, h, &s, &w, &val);
			if (rc < 0)
				return -1;
			/* 1 is a non-struct slot. The word is in val. */
			if (rc == 1)
				goto decode_val;
			/* 3 is a data body. The word count is in val. */
			if (rc == 3) {
				span = w;
				nwords = (uint32_t) val;
				pop_after = 0;
				goto clear_words;
			}
			goto resume;
		default:
			return -1;
		}
resume:
		if (k->top < k->base) {
			if (k->outside)
				return 2;
			return 0;
		}
		f = k->top;
		switch (f->kind) {
		case ZK_PAD:
			n = f->datasz;
			goto clear_body;
		case ZK_STRUCT:
			/* The cursor is past the last pointer slot.
			 * A child that emptied this tag does not drop
			 * the pointer slots still left.
			 */
			if (f->slot >= f->ptrs)
				goto clear_done;
			goto struct_slots_body;
		case ZK_PTRS:
			goto ptr_slots;
		case ZK_COMP:
			if ((zc_load(f->body) & 3) != STRUCT_PTR)
				return -1;
			goto comp_slots;
		default:
			return -1;
		}
struct_slots:
		f = k->top;
struct_slots_body:
		/* The slot cursor stays in a local across null slots.
		 * It is stored on the frame only before a live slot
		 * leaves this loop, because the child returns through
		 * resume and the next entry reloads f->slot.
		 */
		{
			uint32_t idx = f->slot;
			uint32_t nptr = f->ptrs;
			uint32_t data = f->datasz;
			char *base = f->body;

			while (idx < nptr) {
				slot = base + data + 8u * idx;
				idx++;
				sv = zc_load(slot);
				if (!sv)
					continue;
				f->slot = idx;
				s = f->s;
				w = slot;
				val = sv;
				goto decode_val;
			}
			f->slot = idx;
		}
		goto clear_done;
ptr_slots:
		f = k->top;
		{
			uint32_t idx = f->slot;
			uint32_t nslot = f->count;
			char *base = f->body;

			while (idx < nslot) {
				slot = base + 8u * idx;
				idx++;
				sv = zc_load(slot);
				if (!sv)
					continue;
				f->slot = idx;
				s = f->s;
				w = slot;
				val = sv;
				goto decode_val;
			}
			f->slot = idx;
		}
		if (!mul_size((size_t) f->count, 8u, &n))
			return -1;
		goto clear_body;
comp_slots:
		f = k->top;
		stride = (size_t) f->datasz + 8u * (size_t) f->ptrs;
		if (!f->ptrs || !f->count) {
			total = 0;
			if (f->count && stride &&
			    !mul_size(stride, (size_t) f->count, &total))
				return -1;
			if (total > (size_t) -1 - 8u)
				return -1;
			n = total + 8u;
			goto clear_body;
		}
		if ((size_t) f->count > (size_t) -1 / (size_t) f->ptrs)
			return -1;
		slots = (size_t) f->count * (size_t) f->ptrs;
		while (f->slot < slots) {
			e = f->slot / (size_t) f->ptrs;
			j = f->slot % (size_t) f->ptrs;
			slot = f->body + 8u + e * stride + f->datasz + 8u * j;
			f->slot++;
			sv = zc_load(slot);
			if (!sv)
				continue;
			s = f->s;
			w = slot;
			val = sv;
			goto decode_val;
		}
		if (!mul_size(stride, (size_t) f->count, &total) ||
		    total > (size_t) -1 - 8u)
			return -1;
		n = total + 8u;
		goto clear_body;
	}
clear_body:
	/* Pad, pointer-list and composite bodies share this clear.
	 * The frame is popped after the words are stored.
	 */
	span = f->body;
	nwords = (uint32_t) (n >> 3);
	pop_after = 1;
	goto clear_words;
pop_frame:
	/* The table and the chunk base stay put while a chain unwinds.
	 * A list or pad pop loads them once, then shares the pop below.
	 */
	ht = h->e;
	basep = k->base;
pop_chain:
	/* One pop clears the slot and steps to the parent frame. */
	f = k->top;
	if (f->hslot) {
		ht[f->hslot - 1u].w = 0;
		h->used--;
	}
	if (f == basep) {
		if (k->cur->prev) {
			k->cur = k->cur->prev;
			zfocus(k);
			basep = k->base;
			k->top = k->lim - 1;
		} else {
			k->top = basep - 1;
			return 0;
		}
	} else
		k->top = f - 1;
	/* A struct parent with no pointer slot left is cleared next.
	 * That clear keeps this table pointer and this chunk base.
	 */
	if (k->top >= basep && k->top->kind == ZK_STRUCT &&
	    k->top->slot >= k->top->ptrs)
		goto clear_hot;
	goto resume;
clear_done:
	ht = h->e;
	basep = k->base;
clear_hot:
	/* The high half is the data-word count and the pointer count.
	 * A match clears from the frame. An empty or zero-size tag has
	 * no body. A different size is cleared only when the new span fits.
	 */
	f = k->top;
	{
		uint64_t ctag = zc_load(f->w);
		uint32_t hi = (uint32_t) (ctag >> 32);
		uint32_t expect = (f->ptrs << 16) | (f->datasz >> 3);
		uint32_t nw;

		if (hi == expect) {
			/* count is 1 only when a one-pointer slot walk
			 * recorded a far pad or a composite overrun.
			 * Subtracting it leaves the data words. A zero
			 * count clears the body.
			 */
			nw = (f->datasz >> 3) + f->ptrs - f->count;
		} else if (hi != 0) {
			/* The stored tag names a different body. */
			nw = zrefit(f, hi);
			if (nw == (uint32_t) -1)
				return -1;
		} else
			nw = 0;
		span = f->body;
		nwords = nw;
	}
	if (nwords)
		zwords((uint64_t *) (void *) span, nwords);
	goto pop_chain;
clear_words:
	/* Every replaced body uses this one word clear. A data body
	 * resumes. A finished frame is popped.
	 */
	if (nwords)
		zwords((uint64_t *) (void *) span, nwords);
	if (pop_after)
		goto pop_frame;
	goto resume;
}

static void zrelease(struct zst *k, struct zhash *h)
{
	struct zchunk *c = k->head;

	while (c) {
		struct zchunk *nxt = c->next;

		if ((void *) c != k->block)
			capn_freemem(c);
		c = nxt;
	}
	if (h->own)
		capn_freemem(h->e);
	if (k->block)
		capn_freemem(k->block);
	k->head = NULL;
	k->cur = NULL;
	k->top = NULL;
	k->base = NULL;
	k->lim = NULL;
	k->block = NULL;
	h->e = NULL;
	h->cap = 0;
	h->used = 0;
	h->own = 0;
}

static int zreserve(struct zst *k, struct zhash *h)
{
	size_t nfr = (size_t) Z_FRAMES0 + 1u;
	size_t frames = sizeof(struct zchunk) + nfr * sizeof(struct zfr);
	size_t table = (size_t) Z_TABLE0 * sizeof(struct zent);
	size_t bytes;
	char *block;
	struct zchunk *c;

	if (frames > SIZE_MAX - table)
		return -1;
	bytes = frames + table;
	block = (char *) capn_alloc(bytes);
	if (!block)
		return -1;
	zwords((uint64_t *) (void *) (block + frames), (uint32_t) (table >> 3));
	c = (struct zchunk *) (void *) block;
	c->prev = NULL;
	c->next = NULL;
	c->cap = Z_FRAMES0;
	k->block = block;
	k->head = c;
	k->cur = c;
	zfocus(k);
	k->top = k->base - 1;
	h->e = (struct zent *) (void *) (block + frames);
	h->cap = Z_TABLE0;
	h->used = 0;
	h->own = 0;
	return 0;
}

static int zclear_word(struct capn_segment *s, char *w)
{
	struct zst k;
	struct zhash h;
	int rc;

	memset(&k, 0, sizeof k);
	memset(&h, 0, sizeof h);
	if (zreserve(&k, &h))
		return -1;
	if (!zseg_ok(s) || !s->data) {
		zrelease(&k, &h);
		return -1;
	}
	rc = zrun(&k, &h, s, w);
	zrelease(&k, &h);
	if (rc < 0)
		return -1;
	return rc;
}
static int finish_null(struct capn_segment *s, char *data,
		struct capn_ptr *to, struct capn_ptr *from)
{
	int rc;

	rc = zclear_word(s, data);
	/* 2 means the body's start is outside the segment. The null
	 * clear does not erase the pointer word in that case.
	 */
	if (rc == 0)
		memset(data, 0, 8);
	else
		rc = -1;
	capn_freemem(to);
	capn_freemem(from);
	return rc;
}

static void copy_list_member(capn_ptr* t, capn_ptr *f, int *dep) {
	/* copy struct data */
	int sz = min(t->datasz, f->datasz);
	memcpy(t->data, f->data, sz);
	memset(t->data + sz, 0, t->datasz - sz);
	t->data += t->datasz;
	f->data += f->datasz;

	/* Every destination pointer is visited. A null or absent source
	 * pointer is stored as null by the copy loop. */
	if (t->ptrs) {
		t->type = CAPN_PTR_LIST;
		t->len = t->ptrs;
		(*dep)++;
	}
}

int capn_setp(capn_ptr p, int off, capn_ptr tgt) {
	struct capn_ptr *to, *from;
	struct capn *src;
	char *data = NULL;
	size_t nb = 0;
	int err, dep = 0, cap, rc = -1, fresh = 0;
	capn_ptr far_tgt;

	capn_resolve(&p);
	if (off < 0)
		return -1;
	/* A null value into an empty slot stores nothing and creates
	 * nothing. A list or a struct with no data pointer is not null:
	 * the tag is written at offset 0 and the body is the next word.
	 */
	if (tgt.type != CAPN_LIST && tgt.type != CAPN_STRUCT &&
	    tgt.type != CAPN_PTR_LIST && tgt.type != CAPN_BIT_LIST &&
	    (tgt.type == CAPN_NULL ||
	     (tgt.type != CAPN_INTERFACE && tgt.type != CAPN_FAR_POINTER &&
	      !tgt.data)) &&
	    p.seg && p.data) {
		char *slot = NULL;

		if (p.type == CAPN_PTR_LIST && off < p.len)
			slot = p.data + 8 * off;
		else if (p.type == CAPN_STRUCT && (unsigned) off < p.ptrs)
			slot = p.data + p.datasz + 8 * (size_t) off;
		if (slot && bounds_ok(p.seg, slot, 8) &&
		    capn_flip64(*(uint64_t *) slot) == 0)
			return 0;
	}
	/* C++ copies with the source reader's nesting limit. A builder
	 * has no limit of its own. */
	src = tgt.seg ? tgt.seg->capn : NULL;
	cap = session_nesting(src);
	if (cap < 1 || cap > INT_MAX - 2 ||
	    (size_t) cap + 2 > (size_t) -1 / sizeof(*to))
		return -1;
	cap += 2;
	nb = (size_t) cap * sizeof(*to);
	to = (struct capn_ptr *) capn_alloc(nb);
	from = (struct capn_ptr *) capn_alloc(nb);
	if (!to || !from)
		goto done;

	far_tgt = tgt;
	capn_resolve(&tgt);

	switch (p.type) {
	case CAPN_LIST: {
		char *el;
		int i;

		if (off >= p.len || tgt.type != CAPN_STRUCT)
			goto done;
		el = p.data + (size_t) off * (p.datasz + 8u * (size_t) p.ptrs);
		/* copyContentFrom returns when the source is this element.
		 * Zeroing first would wipe the object it is about to copy. */
		if (tgt.seg == p.seg && tgt.data && tgt.data == el) {
			rc = 0;
			goto done;
		}
		/* Each old pointer is checked and stored. A later failure
		 * leaves the words already stored at zero.
		 */
		if (p.ptrs && p.seg && el) {
			for (i = 0; i < (int) p.ptrs; i++) {
				int crc = zclear_word(p.seg,
						el + p.datasz + 8u * (unsigned) i);

				/* 2 means the old body's start is outside
				 * the segment. The new pointer is still
				 * stored.
				 */
				if (crc && crc != 2)
					goto done;
			}
		}
		to[0] = p;
		to[0].data = el;
		from[0] = tgt;
		fresh = 1;
		copy_list_member(to, from, &dep);
		break;
	}

	case CAPN_BIT_LIST: {
		capn_list1 dst;
		int val;
		if (off < 0 || off >= p.len)
			goto done;
		if (tgt.type == CAPN_NULL || tgt.data == NULL) {
			val = 0;
		} else if (tgt.type == CAPN_BIT_LIST) {
			capn_list1 src;
			src.p = tgt;
			val = capn_get1(src, 0);
		} else if (tgt.type == CAPN_STRUCT && tgt.datasz >= 1 && tgt.data) {
			val = (tgt.data[0] & 1) != 0;
		} else {
			goto done;
		}
		dst.p = p;
		rc = capn_set1(dst, off, val);
		goto done;
	}

	case CAPN_PTR_LIST:
		if (off >= p.len)
			goto done;
		data = p.data + 8*off;
		goto copy_ptr;

	case CAPN_STRUCT:
		if (off >= p.ptrs)
			goto done;
		data = p.data + p.datasz + 8*off;
		goto copy_ptr;

	copy_ptr:
		/* A standalone struct in this message is adopted. A
		 * composite list element is copied. A null source stores
		 * null and does not copy. */
		if (p.seg && bounds_ok(p.seg, data, 8) &&
		    capn_flip64(*(uint64_t *) data) != 0) {
			if (tgt.type == CAPN_NULL ||
			    (tgt.type != CAPN_INTERFACE && !tgt.data))
				return finish_null(p.seg, data, to, from);
			fresh = 1;
			/* The copy's storage is taken before the old object is
			 * cleared. A refused create stores nothing. A failure
			 * while clearing leaves the words already zeroed.
			 */
			*to = new_clone(p.seg, tgt);
			if (tgt.type != CAPN_NULL && tgt.type != CAPN_INTERFACE &&
			    !to->data)
				goto done;
			{
				int crc = zclear_word(p.seg, data);

				/* 2 means the old body's start is outside
				 * the segment. The new pointer is still
				 * stored.
				 */
				if (crc && crc != 2)
					goto done;
			}
			from[0] = tgt;
			from[0].nesting_valid = 1;
			from[0].nesting = session_nesting(src);
			if (tgt.type == CAPN_PTR_LIST && tgt.len == 1 && tgt.seg &&
			    tgt.data == tgt.seg->data)
				from[0].nesting++;
			if (copy_ptr(p.seg, data, to, from, &dep, fresh, 1))
				goto done;
			break;
		}
		/* An unresolved far word is not a value. Follow it and
		 * deep-copy the object, as C++ copyPointer does. Copying the
		 * word aliases the landing pad, and (val & 3) == FAR_PTR is
		 * also true of a double far (DOUBLE_PTR == 6). A follow that
		 * fails (missing segment, out of range) stores null. */
		if (far_tgt.type == CAPN_FAR_POINTER && p.seg != NULL) {
			int follow = 0;
			if (far_tgt.seg != NULL && far_tgt.data != NULL &&
			    bounds_ok(far_tgt.seg, far_tgt.data, 8)) {
				uint64_t val = capn_flip64(*(uint64_t *) far_tgt.data);
				unsigned kind = (unsigned) (val & 7);
				if (kind == FAR_PTR || kind == DOUBLE_PTR)
					follow = 1;
			}
			if (follow) {
				if (tgt.type == CAPN_NULL || tgt.seg == NULL ||
				    tgt.data == NULL) {
					memset(&tgt, 0, sizeof tgt);
				} else if (tgt.seg->capn == p.seg->capn) {
					from[0] = tgt;
					from[0].nesting_valid = 1;
					from[0].nesting = session_nesting(src);
					/* capn_root is the pointer word, not the
					 * object. The object is the next check. */
					if (tgt.type == CAPN_PTR_LIST && tgt.len == 1 &&
					    tgt.data == tgt.seg->data)
						from[0].nesting++;
					if (copy_ptr(p.seg, data, to, from, &dep, fresh, 0))
						goto done;
					break;
				}
			}
		}
		err = write_ptr(p.seg, data, tgt);
		if (err != NEED_TO_COPY) {
			rc = err;
			goto done;
		}

		/* Depth first copy the source whilst using a pointer stack to
		 * maintain the ptr to set and size left to copy at each level.
		 * We also maintain a rbtree (capn->copy) of the copies indexed
		 * by the source data. This way we can detect overlapped
		 * pointers in the source (and bail) and recursive structures
		 * (and point to the previous copy).
		 */

		from[0] = tgt;
		from[0].nesting_valid = 1;
		from[0].nesting = session_nesting(src);
		/* capn_root is the pointer word, not the object. The
		 * object is the next check. */
		if (tgt.type == CAPN_PTR_LIST && tgt.len == 1 && tgt.seg &&
		    tgt.data == tgt.seg->data)
			from[0].nesting++;
		if (copy_ptr(p.seg, data, to, from, &dep, fresh, 0))
			goto done;
		break;

	default:
		goto done;
	}

	while (dep) {
		struct capn_ptr *tc = &to[dep-1], *tn = &to[dep];
		struct capn_ptr *fc = &from[dep-1], *fn = &from[dep];

		if (dep+1 >= cap) {
			goto done;
		}

		if (!tc->len) {
			dep--;
			if (p.seg && p.seg->capn)
				dup_unwind(p.seg->capn, dep);
			continue;
		}

		if (tc->type == CAPN_LIST) {
			*fn = capn_getp(*fc, 0, 1);
			*tn = capn_getp(*tc, 0, 1);
			/* The element struct is still this list's level.
			 * Following its pointer is the next level. */
			if (fc->nesting_valid) {
				fn->nesting_valid = 1;
				fn->nesting = fc->nesting;
			}

			copy_list_member(tn, fn, &dep);

			fc->data += fc->datasz + 8*fc->ptrs;
			tc->data += tc->datasz + 8*tc->ptrs;
			tc->len--;

		} else { /* CAPN_PTR_LIST */
			if (fc->type == CAPN_STRUCT && !fc->ptrs)
				memset(fn, 0, sizeof(*fn));
			else {
				*fn = read_ptr(fc->seg, fc->data, -1);
				if (!fn->type && fc->seg && fc->seg->capn &&
				    fc->seg->capn->decode_err)
					goto done;
				if (fc->nesting_valid) {
					fn->nesting_valid = 1;
					fn->nesting = fc->nesting - 1;
				}
				if (fc->type == CAPN_STRUCT)
					fc->ptrs--;
				fc->data += 8;
			}
			if (!fn->type)
				memset(tc->data, 0, 8);
			else if (copy_ptr(tc->seg, tc->data, tn, fn, &dep, fresh, 0))
				goto done;
			tc->data += 8;
			tc->len--;
		}
	}

	rc = 0;
done:
	capn_freemem(to);
	capn_freemem(from);
	return rc;
}

int capn_get1(capn_list1 l, int off) {
	char *d;
	int bit;
	capn_ptr p;
	capn_resolve(&l.p);
	p = l.p;
	if (off < 0)
		return 0;

	switch (p.type) {
	case CAPN_BIT_LIST:
		if (off >= p.len || !p.data)
			return 0;
		bit = off + (int) p.ptrs;
		if (bit < 0 || (size_t) bit / 8u >= bit_list_nbytes(&p))
			return 0;
		return (p.data[bit / 8] & (1 << (bit % 8))) != 0;

	case CAPN_LIST:
		if (off >= p.len || p.datasz < 1 || !p.data)
			return 0;
		d = p.data + off * (p.datasz + 8 * p.ptrs);
		return (d[0] & 1) != 0;

	case CAPN_PTR_LIST: {
		capn_ptr el;
		if (off >= p.len)
			return 0;
		el = read_ptr(p.seg, p.data + 8 * off, hop_remaining(p));
		if (el.type == CAPN_STRUCT && el.datasz >= 1 && el.data)
			return (el.data[0] & 1) != 0;
		if (el.type == CAPN_BIT_LIST) {
			capn_list1 bl;
			bl.p = el;
			return capn_get1(bl, 0);
		}
		return 0;
	}

	default:
		return 0;
	}
}

int capn_set1(capn_list1 l, int off, int val) {
	char *d;
	int bit;
	capn_ptr p;
	capn_resolve(&l.p);
	p = l.p;
	if (off < 0)
		return -1;

	switch (p.type) {
	case CAPN_BIT_LIST:
		if (off >= p.len || !p.data)
			return -1;
		bit = off + (int) p.ptrs;
		if (bit < 0 || (size_t) bit / 8u >= bit_list_nbytes(&p))
			return -1;
		if (val) {
			p.data[bit / 8] |= 1 << (bit % 8);
		} else {
			p.data[bit / 8] &= ~(1 << (bit % 8));
		}
		return 0;

	case CAPN_LIST:
		if (off >= p.len || p.datasz < 1 || !p.data)
			return -1;
		d = p.data + off * (p.datasz + 8 * p.ptrs);
		if (val)
			d[0] |= 1;
		else
			d[0] &= ~1;
		return 0;

	case CAPN_PTR_LIST: {
		capn_ptr el;
		if (off >= p.len)
			return -1;
		el = read_ptr(p.seg, p.data + 8 * off, hop_remaining(p));
		if (el.type == CAPN_STRUCT && el.datasz >= 1 && el.data) {
			if (val)
				el.data[0] |= 1;
			else
				el.data[0] &= ~1;
			return 0;
		}
		if (el.type == CAPN_BIT_LIST) {
			capn_list1 bl;
			bl.p = el;
			return capn_set1(bl, 0, val);
		}
		return -1;
	}

	default:
		return -1;
	}
}

int capn_getv1(capn_list1 l, int off, uint8_t *data, int sz) {
	/* Note we only support aligned reads */
	int n;
	capn_ptr p;
	capn_resolve(&l.p);
	p = l.p;
	if (p.type != CAPN_BIT_LIST || (off & 7) != 0 || p.is_list_member ||
	    off < 0 || sz < 0 || off > p.len)
		return -1;

	n = sz < p.len - off ? sz : p.len - off;
	if (n == 0)
		return 0;
	if (!p.data)
		return -1;
	{
		size_t have = bit_list_nbytes(&p);
		size_t byte_off = (size_t) off / 8u;
		size_t want, copy_bytes;
		if (byte_off > have)
			return -1;
		have -= byte_off;
		want = ((size_t) n + 7u) / 8u;
		copy_bytes = want > have ? have : want;
		if (copy_bytes == 0)
			return 0;
		if (copy_bytes <= (size_t) INT_MAX / 8u) {
			int cap_bits = (int) (copy_bytes * 8u);
			if (n > cap_bits)
				n = cap_bits;
		}
		copy_bytes = ((size_t) n + 7u) / 8u;
		if (copy_bytes > have)
			copy_bytes = have;
		memcpy(data, p.data + byte_off, copy_bytes);
	}
	return n;
}

int capn_setv1(capn_list1 l, int off, const uint8_t *data, int sz) {
	/* Note we only support aligned writes */
	int n, whole;
	capn_ptr p = l.p;
	capn_resolve(&p);
	if (p.type != CAPN_BIT_LIST || (off & 7) != 0 || p.is_list_member ||
	    off < 0 || sz < 0 || off > p.len)
		return -1;

	n = sz < p.len - off ? sz : p.len - off;
	if (n == 0)
		return 0;
	if (!p.data || !data)
		return -1;
	{
		size_t have = bit_list_nbytes(&p);
		size_t byte_off = (size_t) off / 8u;
		size_t want, copy_bytes;
		if (byte_off > have)
			return -1;
		have -= byte_off;
		want = ((size_t) n + 7u) / 8u;
		copy_bytes = want > have ? have : want;
		if (copy_bytes == 0)
			return 0;
		if (copy_bytes <= (size_t) INT_MAX / 8u) {
			int cap_bits = (int) (copy_bytes * 8u);
			if (n > cap_bits)
				n = cap_bits;
		}
		copy_bytes = ((size_t) n + 7u) / 8u;
		if (copy_bytes > have)
			copy_bytes = have;
		whole = n / 8;
		if ((size_t) whole > copy_bytes)
			whole = (int) copy_bytes;
		memcpy(p.data + byte_off, data, (size_t) whole);
		if ((n & 7) && (size_t) whole < copy_bytes) {
			/* Leave the bits past the last element written alone. */
			uint8_t keep = (uint8_t) (0xff << (n & 7));
			uint8_t *last = (uint8_t *) p.data + byte_off + (size_t) whole;
			*last = (uint8_t) ((*last & keep) | (data[whole] & ~keep));
		}
	}
	return n;
}

/* pull out whether we add a tag or not as a define so the unit test can
 * test double far pointers by not creating tags */
#ifndef ADD_TAG
#define ADD_TAG 1
#endif

/* Largest element count a list pointer can carry (29 bits). A segment
 * holds at most 2^29-1 words, and a fresh segment also stores the far
 * landing pad, so one object stops one word short of that. */
#define MAX_LIST_ELEMS ((int64_t) CAPN_MAX_LIST_ELEMS)
#define CAPN_MAX_SEGMENT_BYTES ((((size_t) 1 << 29) - 1u) * 8u)
#define MAX_ALLOC_BYTES ((int64_t) (CAPN_MAX_SEGMENT_BYTES - 8u))

static void new_object(capn_ptr *p, size_t bytes) {
	struct capn_segment *s = p->seg;

	if (!s) {
		memset(p, 0, sizeof(*p));
		return;
	}

	/* pointer needs to be initialised to get a valid offset on write */
	if (!bytes) {
		p->data = s->data + s->len;
		return;
	}
	if (bytes > (size_t) MAX_ALLOC_BYTES) {
		memset(p, 0, sizeof(*p));
		return;
	}

	/* all allocations are 8 byte aligned */
	bytes = (bytes + 7) & ~7;

	if (s->len <= s->cap && (size_t) bytes <= s->cap - s->len) {
		p->data = s->data + s->len;
		s->len += (size_t) bytes;
		return;
	}
	/* add a tag whenever we switch segments so that write_ptr can
	 * use it */
	p->data = new_data(s->capn, bytes + ADD_TAG*8, &p->seg);
	if (!p->data) {
		memset(p, 0, sizeof(*p));
		return;
	}

	if (ADD_TAG) {
		if (write_ptr_tag(p->data, *p, 0)) {
			memset(p, 0, sizeof(*p));
			return;
		}
		p->data += 8;
		p->has_ptr_tag = 1;
	}
}

capn_ptr capn_root(struct capn *c) {
	capn_ptr r = {CAPN_PTR_LIST};
	r.seg = lookup_segment(c, NULL, 0);
	r.data = r.seg ? r.seg->data : new_data(c, 8, &r.seg);
	r.len = 1;
	r.nesting_valid = 1;
	r.nesting = session_nesting(c);

	if (!r.seg || r.seg->cap < 8) {
		/* The segment is real and too short for a pointer.
		 * The reader was built; this read is what fails. */
		int missing = r.seg && r.seg->cap < 8;
		memset(&r, 0, sizeof(r));
		if (missing)
			c->decode_err = 1;
	} else if (r.seg->len < 8) {
		r.seg->len = 8;
	}

	return r;
}

int capn_set_root(struct capn *c, capn_ptr p) {
	capn_ptr r = capn_root(c);

	/* capn_root leaves a word in the segment, or a null data pointer. */
	return capn_setp(r, 0, p);
}

static int word_zero(const char *d)
{
	return capn_flip64(*(const uint64_t *) d) == 0;
}

static int trunc_data_words(const char *data, int datasz)
{
	int n = datasz / 8;

	while (n > 0 && word_zero(data + (n - 1) * 8))
		n--;
	return n;
}

static int trunc_ptr_words(const char *data, int datasz, int ptrs)
{
	int n = ptrs;

	while (n > 0 && word_zero(data + datasz + (n - 1) * 8))
		n--;
	return n;
}

static void trunc_composite(capn_ptr list, int *out_dw, int *out_pw)
{
	int dw = (int) (list.datasz / 8);
	int pw = (int) list.ptrs;
	int i, stride;

	stride = (int) list.datasz + 8 * (int) list.ptrs;
	while (dw > 0) {
		int allz = 1;
		for (i = 0; i < list.len; i++) {
			if (!word_zero(list.data + i * stride + (dw - 1) * 8)) {
				allz = 0;
				break;
			}
		}
		if (!allz)
			break;
		dw--;
	}
	while (pw > 0) {
		int allz = 1;
		for (i = 0; i < list.len; i++) {
			if (!word_zero(list.data + i * stride + list.datasz + (pw - 1) * 8)) {
				allz = 0;
				break;
			}
		}
		if (!allz)
			break;
		pw--;
	}
	*out_dw = dw;
	*out_pw = pw;
}

static size_t pad8(size_t n)
{
	if (n > (size_t) -1 - 7)
		return (size_t) -1;
	return (n + 7) & ~(size_t) 7;
}

static int load_child(struct capn_segment *s, char *d, int rem, capn_ptr *out)
{
	int z;

	/* A null word ends the chain. C++ copyPointer returns before the
	 * nesting check on a null pointer, so the word at the limit is
	 * legal. A non-null word at rem 0 still fails. */
	z = ptr_word_null(s, d);
	if (z < 0)
		return -1;
	if (z) {
		memset(out, 0, sizeof(*out));
		return 0;
	}
	if (rem <= 0)
		return -1;
	*out = read_ptr(s, d, rem);
	if (out->type == CAPN_NULL)
		return -1;
	return 0;
}

static int canon_add(size_t *total, size_t add, size_t limit)
{
	if (add > limit || *total > limit - add)
		return -1;
	*total += add;
	return 0;
}

static char *canon_alloc(struct capn_segment *s, size_t n)
{
	char *p;

	if (n == 0)
		return s->data + s->len;
	if (s->len > s->cap || n > s->cap - s->len)
		return NULL;
	p = s->data + s->len;
	s->len += n;
	return p;
}

static int canon_emit(struct capn_segment *ds, char *ptr_loc, capn_ptr p,
		      int rem, struct capn_vset *vs);

static int canon_measure(capn_ptr p, int rem, struct capn_vset *vs,
			 size_t *total, size_t limit)
{
	int i, j, ent, dw, pw, stride;
	size_t add, nbytes;
	capn_ptr ch;

	if (p.type == CAPN_NULL)
		return 0;
	/* C++ 1.4.0 refuses a canonical message that contains a capability. */
	if (p.type == CAPN_INTERFACE)
		return -1;

	ent = vset_reenter(vs, p);
	if (ent < 0)
		return -1;
	if (ent == 2)
		return 0;

	switch (p.type) {
	case CAPN_STRUCT:
		dw = trunc_data_words(p.data, (int) p.datasz);
		pw = trunc_ptr_words(p.data, (int) p.datasz, (int) p.ptrs);
		if (dw == 0 && pw == 0) {
			vset_leave(vs, p);
			return 0;
		}
		add = (size_t) dw * 8u + (size_t) pw * 8u;
		if (canon_add(total, add, limit))
			goto fail;
		for (i = 0; i < pw; i++) {
			if (load_child(p.seg, p.data + p.datasz + 8 * i, rem, &ch))
				goto fail;
			if (canon_measure(ch, rem - 1, vs, total, limit))
				goto fail;
		}
		break;

	case CAPN_PTR_LIST:
		if (!mul_size((size_t) p.len, 8, &add))
			goto fail;
		if (canon_add(total, add, limit))
			goto fail;
		for (i = 0; i < p.len; i++) {
			if (load_child(p.seg, p.data + 8 * i, rem, &ch))
				goto fail;
			if (canon_measure(ch, rem - 1, vs, total, limit))
				goto fail;
		}
		break;

	case CAPN_BIT_LIST:
		nbytes = ((size_t) p.len + 7) / 8;
		add = pad8(nbytes);
		if (add == (size_t) -1 || canon_add(total, add, limit))
			goto fail;
		break;

	case CAPN_LIST:
		if (p.is_composite_list) {
			/* getStructElement needs a nesting level for every
			 * element, including one with no pointers. */
			if (p.len > 0 && rem <= 0)
				goto fail;
			trunc_composite(p, &dw, &pw);
			if (!mul_size((size_t) p.len, (size_t) dw + (size_t) pw, &add))
				goto fail;
			if (!mul_size(add, 8, &add))
				goto fail;
			if (add > (size_t) -1 - 8)
				goto fail;
			add += 8;
			if (canon_add(total, add, limit))
				goto fail;
			stride = (int) p.datasz + 8 * (int) p.ptrs;
			for (i = 0; i < p.len; i++) {
				char *el = p.data + i * stride;
				for (j = 0; j < pw; j++) {
					if (load_child(p.seg, el + p.datasz + 8 * j, rem, &ch))
						goto fail;
					if (canon_measure(ch, rem - 1, vs, total, limit))
						goto fail;
				}
			}
		} else {
			if (p.datasz <= 0 || p.len <= 0) {
				add = 0;
			} else {
				if (!mul_size((size_t) p.len, (size_t) p.datasz, &nbytes))
					goto fail;
				add = pad8(nbytes);
				if (add == (size_t) -1)
					goto fail;
			}
			if (canon_add(total, add, limit))
				goto fail;
		}
		break;

	default:
		goto fail;
	}

	vset_leave(vs, p);
	return 0;
fail:
	vset_leave(vs, p);
	return -1;
}

static int canon_emit(struct capn_segment *ds, char *ptr_loc, capn_ptr p,
		      int rem, struct capn_vset *vs)
{
	int i, j, ent, dw, pw, stride, tstride;
	size_t add, nbytes;
	char *obj, *el, *dst_el;
	capn_ptr ch, tag;
	uint64_t hdr;

	if (p.type == CAPN_NULL) {
		memset(ptr_loc, 0, 8);
		return 0;
	}
	/* Same refusal as canon_measure, so a capability is never written. */
	if (p.type == CAPN_INTERFACE)
		return -1;

	ent = vset_reenter(vs, p);
	if (ent < 0)
		return -1;
	if (ent == 2) {
		memset(ptr_loc, 0, 8);
		return 0;
	}

	switch (p.type) {
	case CAPN_STRUCT:
		dw = trunc_data_words(p.data, (int) p.datasz);
		pw = trunc_ptr_words(p.data, (int) p.datasz, (int) p.ptrs);
		if (dw == 0 && pw == 0) {
			tag = p;
			tag.datasz = 0;
			tag.ptrs = 0;
			if (write_ptr_tag(ptr_loc, tag, -8))
				goto fail;
			vset_leave(vs, p);
			return 0;
		}
		add = (size_t) dw * 8u + (size_t) pw * 8u;
		obj = canon_alloc(ds, add);
		if (!obj)
			goto fail;
		tag = p;
		tag.datasz = (unsigned) dw * 8u;
		tag.ptrs = (unsigned) pw;
		if (write_ptr_tag(ptr_loc, tag, (int64_t) (obj - ptr_loc - 8)))
			goto fail;
		if (dw)
			memcpy(obj, p.data, (size_t) dw * 8u);
		for (i = 0; i < pw; i++) {
			if (load_child(p.seg, p.data + p.datasz + 8 * i, rem, &ch))
				goto fail;
			if (canon_emit(ds, obj + (size_t) dw * 8u + 8 * (size_t) i,
				       ch, rem - 1, vs))
				goto fail;
		}
		break;

	case CAPN_PTR_LIST:
		if (!mul_size((size_t) p.len, 8, &add))
			goto fail;
		obj = canon_alloc(ds, add);
		if (!obj && add != 0)
			goto fail;
		if (write_ptr_tag(ptr_loc, p, (int64_t) (obj - ptr_loc - 8)))
			goto fail;
		for (i = 0; i < p.len; i++) {
			if (load_child(p.seg, p.data + 8 * i, rem, &ch))
				goto fail;
			if (canon_emit(ds, obj + 8 * (size_t) i, ch, rem - 1, vs))
				goto fail;
		}
		break;

	case CAPN_BIT_LIST:
		nbytes = ((size_t) p.len + 7) / 8;
		add = pad8(nbytes);
		if (add == (size_t) -1)
			goto fail;
		obj = canon_alloc(ds, add);
		if (!obj && add != 0)
			goto fail;
		if (write_ptr_tag(ptr_loc, p, (int64_t) (obj - ptr_loc - 8)))
			goto fail;
		if (nbytes)
			memcpy(obj, p.data, nbytes);
		if (p.len & 7)
			obj[nbytes - 1] = (char) ((unsigned char) obj[nbytes - 1]
						  & ((1u << (p.len & 7)) - 1u));
		break;

	case CAPN_LIST:
		if (p.is_composite_list) {
			/* getStructElement needs a nesting level for every
			 * element, including one with no pointers. */
			if (p.len > 0 && rem <= 0)
				goto fail;
			trunc_composite(p, &dw, &pw);
			if (!mul_size((size_t) p.len, (size_t) dw + (size_t) pw, &add))
				goto fail;
			if (!mul_size(add, 8, &add))
				goto fail;
			if (add > (size_t) -1 - 8)
				goto fail;
			add += 8;
			obj = canon_alloc(ds, add);
			if (!obj)
				goto fail;
			tag = p;
			tag.datasz = (unsigned) dw * 8u;
			tag.ptrs = (unsigned) pw;
			if (write_ptr_tag(ptr_loc, tag, (int64_t) (obj - ptr_loc - 8)))
				goto fail;
			hdr = STRUCT_PTR | (U64(p.len) << 2)
				| (U64(dw) << 32) | (U64(pw) << 48);
			*(uint64_t *) obj = capn_flip64(hdr);
			stride = (int) p.datasz + 8 * (int) p.ptrs;
			tstride = dw * 8 + pw * 8;
			for (i = 0; i < p.len; i++) {
				el = p.data + i * stride;
				dst_el = obj + 8 + (size_t) i * (size_t) tstride;
				if (dw)
					memcpy(dst_el, el, (size_t) dw * 8u);
			}
			for (i = 0; i < p.len; i++) {
				el = p.data + i * stride;
				dst_el = obj + 8 + (size_t) i * (size_t) tstride;
				for (j = 0; j < pw; j++) {
					if (load_child(p.seg, el + p.datasz + 8 * j, rem, &ch))
						goto fail;
					if (canon_emit(ds, dst_el + (size_t) dw * 8u
							    + 8 * (size_t) j,
						       ch, rem - 1, vs))
						goto fail;
				}
			}
		} else {
			if (p.datasz <= 0 || p.len <= 0) {
				add = 0;
			} else {
				if (!mul_size((size_t) p.len, (size_t) p.datasz, &nbytes))
					goto fail;
				add = pad8(nbytes);
				if (add == (size_t) -1)
					goto fail;
			}
			obj = canon_alloc(ds, add);
			if (!obj && add != 0)
				goto fail;
			if (write_ptr_tag(ptr_loc, p, (int64_t) (obj - ptr_loc - 8)))
				goto fail;
			if (add && p.datasz > 0 && p.len > 0)
				memcpy(obj, p.data, (size_t) p.len * (size_t) p.datasz);
		}
		break;

	default:
		goto fail;
	}

	vset_leave(vs, p);
	return 0;
fail:
	vset_leave(vs, p);
	return -1;
}

int capn_canonicalize(struct capn *src, struct capn *dst)
{
	size_t saved, limit, need;
	int rc = -1, nest, z;
	struct capn_vset vs;
	struct capn_segment *s;
	capn_ptr root, first;
	int64_t create_sz;

	if (!src || !dst || src == dst || !dst->create)
		return -1;
	if (dst->segnum != 0)
		return -1;

	saved = src->traversal_used;
	memset(&vs, 0, sizeof(vs));
	memset(&first, 0, sizeof(first));
	limit = src->traversal_limit ? src->traversal_limit : CAPN_TRAVERSAL_DEFAULT;
	nest = session_nesting(src);
	need = 8;

	if (!src->seglist) {
		first.type = CAPN_NULL;
		goto alloc;
	}

	root = capn_root(src);
	if (!root.seg || !root.data)
		goto done;
	z = ptr_word_null(root.seg, root.data);
	if (z < 0)
		goto done;
	if (z) {
		first.type = CAPN_NULL;
		goto alloc;
	}
	first = read_ptr(root.seg, root.data, nest);
	if (first.type == CAPN_NULL)
		goto done;
	/* Only a struct root can be canonicalized. Lists can be canonical
	 * messages, but C++ exposes canonicalize() only for structs. */
	if (first.type != CAPN_STRUCT)
		goto done;
	/* C++ totalSize() gives the root struct body back. The copy
	 * then charges each child, including one word per void element,
	 * and does not charge that body again. */
	{
		size_t body = (size_t) first.datasz + 8u * (size_t) first.ptrs;
		if (src->traversal_used >= body)
			src->traversal_used -= body;
		else
			src->traversal_used = 0;
	}

	if (vset_init(&vs))
		goto done;
	if (canon_measure(first, hop_remaining(first), &vs, &need, limit))
		goto done;
	vset_free(&vs);
	memset(&vs, 0, sizeof(vs));
	src->traversal_used = saved;

alloc:
	if (need < 8 || need > (size_t) INT_MAX)
		goto done;
	create_sz = (int64_t) need;
	s = dst->create(dst->user, 0, (int) create_sz);
	if (!s)
		goto done;
	capn_append_segment(dst, s);
	if (s->cap < need)
		goto done;
	s->len = 8;

	if (first.type == CAPN_NULL) {
		/* C++ canonicalize writes an empty struct for a null root. */
		*(uint64_t *) s->data = capn_flip64(0x00000000fffffffcULL);
		rc = 0;
		goto done;
	}

	if (vset_init(&vs))
		goto done;
	if (canon_emit(s, s->data, first, hop_remaining(first), &vs))
		goto done;
	rc = 0;
done:
	src->traversal_used = saved;
	vset_free(&vs);
	return rc;
}

static int struct_dims_ok(int datasz, int ptrs) {
	return datasz >= 0 && ptrs >= 0 &&
		datasz <= CAPN_MAX_STRUCT_WORDS * 8 &&
		ptrs <= CAPN_MAX_STRUCT_WORDS;
}

static int alloc_ok(int64_t elems, int64_t bytes) {
	return elems >= 0 && elems <= MAX_LIST_ELEMS && bytes >= 0 && bytes <= MAX_ALLOC_BYTES;
}

static capn_ptr null_ptr(void) {
	capn_ptr p;
	memset(&p, 0, sizeof(p));
	return p;
}

capn_ptr capn_new_struct(struct capn_segment *seg, int datasz, int ptrs) {
	capn_ptr p = {CAPN_STRUCT};
	if (!struct_dims_ok(datasz, ptrs))
		return null_ptr();
	p.seg = seg;
	p.datasz = (unsigned) ((datasz + 7) & ~7);
	p.ptrs = (unsigned) ptrs;
	if ((int) p.datasz != ((datasz + 7) & ~7) || (int) p.ptrs != ptrs)
		return null_ptr();
	{
		size_t bytes;
		if (!mul_size((size_t) p.ptrs, 8, &bytes) ||
		    bytes > (size_t) INT_MAX - p.datasz)
			return null_ptr();
		bytes += p.datasz;
		new_object(&p, (int) bytes);
	}
	return p;
}

capn_ptr capn_new_interface(struct capn_segment *seg, int datasz, int ptrs) {
	/* Capability pointer: A=3, B=0, C=index. No object body.
	 * datasz/ptrs are accepted for ABI compatibility with
	 * capn_new_struct and are not stored. */
	capn_ptr p;
	memset(&p, 0, sizeof(p));
	(void) datasz;
	(void) ptrs;
	if (!seg)
		return p;
	p.type = CAPN_INTERFACE;
	p.seg = seg;
	return p;
}

capn_ptr capn_new_struct_list(struct capn_segment *seg, int sz, int datasz, int ptrs) {
	/* List(Struct) is always C=7 plus a tag, including empty lists
	 * and 0-pointer / 1-word / 0-word structs. List(Void) stays on
	 * capn_new_list(seg, n, 0, 0). */
	capn_ptr p = {CAPN_LIST};
	if (!struct_dims_ok(datasz, ptrs) ||
	    !alloc_ok(sz, (int64_t) sz * ((((int64_t) datasz + 7) & ~7LL) + 8LL * ptrs) + 8))
		return null_ptr();
	p.seg = seg;
	p.len = sz;
	p.is_composite_list = 1;
	p.datasz = (unsigned) ((datasz + 7) & ~7);
	p.ptrs = (unsigned) ptrs;
	if ((int) p.datasz != ((datasz + 7) & ~7) || (int) p.ptrs != ptrs)
		return null_ptr();
	{
		int64_t stride = (int64_t) p.datasz + 8LL * (int64_t) p.ptrs;
		int64_t bytes = (int64_t) p.len * stride + 8;
		if (bytes < 0 || bytes > MAX_ALLOC_BYTES)
			return null_ptr();
		new_object(&p, (size_t) bytes);
	}
	if (p.data) {
		uint64_t hdr = STRUCT_PTR | (U64(p.len) << 2) | (U64(p.datasz/8) << 32) | (U64(p.ptrs) << 48);
		*(uint64_t*) p.data = capn_flip64(hdr);
		p.data += 8;
	}
	return p;
}

capn_ptr capn_new_list(struct capn_segment *seg, int sz, int datasz, int ptrs) {
	capn_ptr p = {CAPN_LIST};
	if (datasz < 0 || ptrs < 0 || sz < 0)
		return null_ptr();
	p.seg = seg;
	p.len = sz;

	if (ptrs || datasz > 8) {
		return capn_new_struct_list(seg, sz, datasz, ptrs);
	} else {
		/* Charge the element width. Eight bytes for every width
		 * refuses a byte list C++ 1.4.0 allocates. */
		int64_t nbytes = (int64_t) sz * (int64_t) datasz;
		if (datasz > 4)
			nbytes = (int64_t) sz * 8;
		else if (datasz > 2)
			nbytes = (int64_t) sz * 4;
		else if (datasz > 1)
			nbytes = (int64_t) sz * 2;
		if (!alloc_ok(sz, nbytes))
			return null_ptr();
	}
	if (datasz > 4) {
		p.datasz = 8;
		new_object(&p, (size_t) p.len * 8u);
	} else if (datasz > 2) {
		p.datasz = 4;
		new_object(&p, (size_t) p.len * 4u);
	} else {
		p.datasz = datasz;
		new_object(&p, (size_t) p.len * (size_t) datasz);
	}

	return p;
}

capn_list1 capn_new_list1(struct capn_segment *seg, int sz) {
	capn_list1 l = {{CAPN_BIT_LIST}};
	size_t nbytes;

	if (sz < 0 || (int64_t) sz > MAX_LIST_ELEMS) {
		l.p = null_ptr();
		return l;
	}
	nbytes = ((size_t) sz + 7u) / 8u;
	if (nbytes > (size_t) MAX_ALLOC_BYTES) {
		l.p = null_ptr();
		return l;
	}
	l.p.seg = seg;
	l.p.len = sz;
	/* datasz cannot hold every wire-legal byte count. Store it when
	 * it fits; a zero means the size is (len + 7) / 8. */
	if (nbytes <= (size_t) CAPN_DATASZ_MAX)
		l.p.datasz = (unsigned) nbytes;
	new_object(&l.p, nbytes);
	if (nbytes != 0 && l.p.data == NULL)
		l.p = null_ptr();
	return l;
}

capn_ptr capn_new_ptr_list(struct capn_segment *seg, int sz) {
	capn_ptr p = {CAPN_PTR_LIST};
	if (!alloc_ok(sz, (int64_t) sz * 8))
		return null_ptr();
	p.seg = seg;
	p.len = sz;
	p.ptrs = 0;
	p.datasz = 0;
	new_object(&p, (size_t) sz * 8u);
	return p;
}

capn_ptr capn_new_string(struct capn_segment *seg, const char *str, ssize_t sz) {
	capn_ptr p = {CAPN_LIST};
	size_t n = (sz >= 0) ? (size_t) sz : strlen(str);
	/* p.len is n + 1, and a list length is 29 bits. MAX_ALLOC_BYTES is
	 * wider than that, so a length in between would not fit the wire. */
	if (n >= (size_t) MAX_LIST_ELEMS)
		return null_ptr();
	p.seg = seg;
	p.len = (int) (n + 1);
	p.datasz = 1;
	new_object(&p, p.len);
	if (p.data) {
		memcpy(p.data, str, p.len - 1);
		p.data[p.len - 1] = '\0';
	}
	return p;
}

/* layout.h ListReader::getPointerElement. A composite element stores
 * its pointers after the data section. List(Text) and List(Data) read
 * that first pointer. layout.c++:2362 accepts the list when the
 * element has a pointer. capn_getp(list, i, 1) still returns the
 * element struct, which struct-list readers use. */
static capn_ptr list_first_pointer(capn_ptr p, int off)
{
	capn_ptr el;

	/* A far pointer stays CAPN_FAR_POINTER until it is resolved, so the
	 * composite check has to follow it. Otherwise the element struct is
	 * what List(Text) and List(Data) see. */
	capn_resolve(&p);
	if (p.type == CAPN_LIST && p.is_composite_list && p.ptrs > 0) {
		el = capn_getp(p, off, 0);
		if (el.type == CAPN_STRUCT && el.ptrs > 0)
			return capn_getp(el, 0, 1);
		return el;
	}
	return capn_getp(p, off, 1);
}

capn_text capn_get_text(capn_ptr p, int off, capn_text def) {
	capn_ptr m = list_first_pointer(p, off);
	capn_text ret = def;
	struct capn *c;

	/* A byte list whose last byte is NUL. An interior NUL is
	 * allowed, matching Text::Reader in C++ 1.4.0. */
	if (m.type == CAPN_LIST && m.datasz == 1 && m.len && m.data
	    && m.data[m.len - 1] == 0) {
		ret.seg = m.seg;
		ret.str = m.data;
		ret.len = m.len - 1;
		return ret;
	}
	/* A wire-null pointer is the default and is not an error.
	 * Any other pointer is text C++ 1.4.0 throws on. */
	if (m.type != CAPN_NULL) {
		c = m.seg ? m.seg->capn : (p.seg ? p.seg->capn : NULL);
		if (c)
			c->decode_err = 1;
	}
	return ret;
}

int capn_set_text(capn_ptr p, int off, capn_text tgt) {
	capn_ptr m = {CAPN_NULL};
	if (tgt.seg) {
		m.type = CAPN_LIST;
		m.seg = tgt.seg;
		m.data = (char*)tgt.str;
		m.len = tgt.len + 1;
		m.datasz = 1;
	} else if (tgt.str) {
		m = capn_new_string(p.seg, tgt.str, tgt.len);
	}
	return capn_setp(p, off, m);
}

capn_data capn_get_data(capn_ptr p, int off) {
	capn_data ret;
	struct capn *c;

	ret.p = list_first_pointer(p, off);
	/* Data is a byte list, including an empty one. A wire-null
	 * pointer is an absent field. Any other pointer is the schema
	 * mismatch C++ 1.4.0 throws. */
	if (ret.p.type == CAPN_LIST && ret.p.datasz == 1)
		return ret;
	if (ret.p.type != CAPN_NULL) {
		c = ret.p.seg ? ret.p.seg->capn : (p.seg ? p.seg->capn : NULL);
		if (c)
			c->decode_err = 1;
	}
	memset(&ret, 0, sizeof(ret));
	return ret;
}

int capn_set_data(capn_ptr p, int off, capn_data tgt) {
	if (tgt.p.type != CAPN_LIST || tgt.p.datasz != 1) {
		memset(&tgt, 0, sizeof(tgt));
	}
	return capn_setp(p, off, tgt.p);
}

#define SZ 8
#include "capn-list.inc"
#undef SZ

#define SZ 16
#include "capn-list.inc"
#undef SZ

#define SZ 32
#include "capn-list.inc"
#undef SZ

#define SZ 64
#include "capn-list.inc"
#undef SZ

static int canon_take(size_t *budget, size_t words)
{
	if (words > *budget)
		return 0;
	*budget -= words;
	return 1;
}

static int canonical_word(struct capn_segment *s, char *ptrword, char **head,
                          size_t *budget, int depth);

static int signed_off(uint64_t val)
{
	int32_t b = (int32_t) ((uint32_t) val & ~3u);
	return (int) (b >> 2);
}

/* Trailing bits and bytes of a primitive list must be zero. */
static int pad_is_clear(const uint8_t *obj, size_t bits, size_t nbytes)
{
	size_t whole = bits / 8u;
	unsigned left = (unsigned) (bits % 8u);
	const uint8_t *b = obj + whole;
	const uint8_t *end = obj + nbytes;

	if (left) {
		uint8_t mask = (uint8_t) ~((1u << left) - 1u);
		if (*b & mask)
			return 0;
		b++;
	}
	while (b < end) {
		if (*b)
			return 0;
		b++;
	}
	return 1;
}

/* C++ isCanonical reads each object before it checks its position.
 * A read that fails throws there, so it is a decode error here. A
 * misplaced or untruncated object is only non-canonical. */
static int canon_bad(struct capn_segment *s)
{
	if (s && s->capn)
		s->capn->decode_err = 1;
	return 0;
}

/* C++ tests the last pointer with isNull(), which is getPointerType().
 * That follows a far pointer, charges its pad, and rejects an unknown
 * kind. Returns 1 when the word is not null, 0 when null, -1 on error. */
static int canon_last_ptr(struct capn_segment *s, char *d, size_t *budget)
{
	uint64_t val = capn_flip64(*(uint64_t *) d);
	struct capn_segment *t;
	size_t off, pad;

	if (val == 0)
		return 0;
	if ((val & 3) == FAR_PTR) {
		t = lookup_segment(s->capn, s, U32(val >> 32));
		if (!t || t->len == 0)
			return -1;
		pad = (val & 4) ? 16 : 8;
		off = (size_t) (U32(val) >> 3) * 8;
		if (off > t->len || t->len - off < pad)
			return -1;
		if (!canon_take(budget, pad / 8u))
			return -1;
		d = t->data + off;
		if (val & 4) {
			uint64_t far = capn_flip64(*(uint64_t *) d);
			struct capn_segment *u;
			u = lookup_segment(t->capn, t, U32(far >> 32));
			if (!u || u->len == 0 || (far & 3) != FAR_PTR)
				return -1;
			d += 8;
		}
		val = capn_flip64(*(uint64_t *) d);
		if ((val & 3) == FAR_PTR)
			return -1;
	}
	if ((val & 3) == OTHER_PTR && U32(val) != OTHER_PTR)
		return -1;
	return 1;
}

/* The caller has bounds-checked and charged the struct. */
static int canonical_struct(struct capn_segment *s, char *obj, int dw, int pw,
                            char **read_head, char **ptr_head, size_t *budget,
                            int depth, int *data_trunc, int *ptr_trunc)
{
	int i;
	char *p;

	if (obj != *read_head)
		return 0;
	if (dw > 0)
		*data_trunc = capn_flip64(*(uint64_t *) (obj + (dw - 1) * 8)) != 0;
	else
		*data_trunc = 1;
	if (pw > 0) {
		int last = canon_last_ptr(s, obj + dw * 8 + (pw - 1) * 8, budget);
		if (last < 0)
			return canon_bad(s);
		*ptr_trunc = last;
	} else {
		*ptr_trunc = 1;
	}
	*read_head = obj + (size_t) (dw + pw) * 8u;
	p = obj + (size_t) dw * 8u;
	for (i = 0; i < pw; i++) {
		if (!canonical_word(s, p + (size_t) i * 8u, ptr_head, budget, depth))
			return 0;
	}
	return 1;
}

/* A composite list is canonical when the tag sits at the read head,
 * the word count matches the elements, and at least one element is
 * truncated in each section. Pointer targets follow the whole list.
 * depth is the level of the list's elements. */
static int canonical_composite(struct capn_segment *s, char *tag, int words,
                               char **head, size_t *budget, int depth)
{
	uint64_t tv;
	int dw, pw, count, stride, i;
	int any_data = 0, any_ptr = 0;
	char *read_head, *ptr_head;
	size_t bytes = (size_t) words * 8u;

	if (!bounds_ok(s, tag, 8) || (bytes && !bounds_ok(s, tag + 8, bytes)))
		return canon_bad(s);
	/* The tag word and the claimed body. */
	if (!canon_take(budget, (size_t) words + 1u))
		return canon_bad(s);
	tv = capn_flip64(*(uint64_t *) tag);
	if ((tv & 3) != STRUCT_PTR)
		return canon_bad(s);
	count = (int) ((U32(tv) >> 2) & 0x1fffffffu);
	dw = (int) U16(tv >> 32);
	pw = (int) U16(tv >> 48);
	stride = dw + pw;
	if ((uint64_t) count * (uint64_t) stride > (uint64_t) words)
		return canon_bad(s);
	/* A stride of zero carries no bytes. Each element still
	 * spends one word. */
	if (stride == 0 && !canon_take(budget, (size_t) count))
		return canon_bad(s);
	if (tag != *head)
		return 0;
	if ((uint64_t) count * (uint64_t) stride != (uint64_t) words)
		return 0;
	read_head = tag + 8;
	if (stride == 0) {
		*head = read_head;
		return 1;
	}
	if (count > 0 && depth <= 0)
		return canon_bad(s);
	ptr_head = read_head + bytes;
	for (i = 0; i < count; i++) {
		int dt = 0, pt = 0;
		char *el = read_head + (size_t) i * (size_t) stride * 8u;
		/* read_head walks the bodies. The first check wants the
		 * current element, so point it at this element. */
		char *body = el;
		if (!canonical_struct(s, el, dw, pw, &body, &ptr_head,
		                      budget, depth - 1, &dt, &pt))
			return 0;
		if (body != el + (size_t) stride * 8u)
			return 0;
		any_data |= dt;
		any_ptr |= pt;
	}
	*head = ptr_head;
	return any_data && any_ptr;
}

static int canonical_word(struct capn_segment *s, char *ptrword, char **head,
                          size_t *budget, int depth)
{
	uint64_t val;
	int off, dw, pw, es, len;
	char *obj;
	size_t bits, nbytes;

	if (!bounds_ok(s, ptrword, 8))
		return canon_bad(s);
	val = capn_flip64(*(uint64_t *) ptrword);
	if (val == 0)
		return 1;
	if ((val & 3) == FAR_PTR || (val & 3) == OTHER_PTR)
		return 0;
	if (depth <= 0)
		return canon_bad(s);
	off = signed_off(val);
	obj = ptrword + 8 + (int64_t) off * 8;
	/* A zero-size object past the segment is clamped to the end,
	 * which is where C++ reads it. An in-range offset is left
	 * where it lands. */
	{
		int zero = 0;
		if ((val & 3) == STRUCT_PTR && U32(val >> 32) == 0)
			zero = 1;
		else if ((val & 3) == LIST_PTR) {
			unsigned esz = (unsigned) ((val >> 32) & 7);
			if (esz == VOID_LIST)
				zero = 1;
			else if (esz != COMPOSITE_LIST && (val >> 35) == 0)
				zero = 1;
		}
		if (zero && (obj < s->data || obj > s->data + s->len))
			obj = s->data + s->len;
	}
	if ((val & 3) == STRUCT_PTR) {
		int dt = 0, pt = 0;
		dw = (int) U16(val >> 32);
		pw = (int) U16(val >> 48);
		if (!bounds_ok(s, obj, (size_t) (dw + pw) * 8u))
			return canon_bad(s);
		if (!canon_take(budget, (size_t) dw + (size_t) pw))
			return canon_bad(s);
		if (dw == 0 && pw == 0)
			return obj == ptrword;
		if (!canonical_struct(s, obj, dw, pw, head, head, budget,
		                      depth - 1, &dt, &pt))
			return 0;
		return dt && pt;
	}
	es = (int) ((val >> 32) & 7);
	len = (int) (val >> 35);
	if (es == COMPOSITE_LIST)
		return canonical_composite(s, obj, len, head, budget, depth - 1);
	if (es == VOID_LIST) {
		/* The landing spot may be the first byte past the segment.
		 * The length is not a size. Each element still spends one
		 * word of the shared budget. */
		if (obj < s->data || obj > s->data + s->len)
			return canon_bad(s);
		if (!canon_take(budget, (size_t) len))
			return canon_bad(s);
		return obj == *head;
	}
	/* A list this long cannot be in bounds of a 32-bit segment. */
	if ((size_t) len > ((size_t) -1 - 63u) / 64u)
		return canon_bad(s);
	if (es == PTR_LIST) {
		int i;
		nbytes = (size_t) len * 8u;
		if (nbytes && !bounds_ok(s, obj, nbytes))
			return canon_bad(s);
		if (!canon_take(budget, (size_t) len))
			return canon_bad(s);
		if (obj != *head)
			return 0;
		*head = obj + nbytes;
		for (i = 0; i < len; i++) {
			if (!canonical_word(s, obj + (size_t) i * 8u, head,
			                    budget, depth - 1))
				return 0;
		}
		return 1;
	}
	bits = (size_t) len * (es == BIT_1_LIST ? 1u : es == BYTE_1_LIST ? 8u :
	                       es == BYTE_2_LIST ? 16u : es == BYTE_4_LIST ? 32u : 64u);
	nbytes = ((bits + 63u) / 64u) * 8u;
	if (nbytes && !bounds_ok(s, obj, nbytes))
		return canon_bad(s);
	if (!canon_take(budget, nbytes / 8u))
		return canon_bad(s);
	if (obj != *head)
		return 0;
	if (nbytes && !pad_is_clear((const uint8_t *) obj, bits, nbytes))
		return 0;
	*head = obj + nbytes;
	return 1;
}

int capn_is_canonical(struct capn *c)
{
	struct capn_segment *s, *n;
	char *head;
	uint64_t root;
	size_t budget, limit;

	if (!c || !c->seglist)
		return 0;
	s = c->seglist;
	/* An empty later segment ends the message. C++ does not see
	 * anything past it, so a canonical first segment still counts. */
	for (n = s->next; n; n = n->next) {
		if (n->len == 0)
			break;
		return 0;
	}
	if (s->len < 8)
		return 0;
	root = capn_flip64(*(uint64_t *) s->data);
	if (root == 0)
		return s->len == 8;
	/* The root pointer word, then every object the walk reads.
	 * One budget covers the whole message, so two void lists add. */
	limit = (c->traversal_limit)
		? c->traversal_limit : CAPN_TRAVERSAL_DEFAULT;
	budget = limit / 8u;
	if (!canon_take(&budget, 1))
		return 0;
	head = s->data + 8;
	if (!canonical_word(s, s->data, &head, &budget, session_nesting(c)))
		return 0;
	return head == s->data + s->len;
}

#if !defined(CAPN_TEST_INCLUDE) && !defined(__KERNEL__)
#define CAPN_DYN_INCLUDED 1
#include "capn-dyn.c"
#endif
