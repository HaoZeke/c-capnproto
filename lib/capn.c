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
#include <errno.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
extern long syscall(long, ...);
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
intern int bounds_ok(struct capn_segment *s,
		const char *p, size_t bytes)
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

static int copy_ptr(struct capn_segment *seg, char *data, struct capn_ptr *t, struct capn_ptr *f, int *dep, int fresh) {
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
	*t = new_clone(seg, *f);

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

/* Builder zero.
 * Shallow objects use the recursive walk, up to eight frames.
 * Past that bound the rest of the object stays in this loop.
 * The clear allocates nothing.
 */

#define ZBUDGET 8
#define ZSTEPS 80000000

#include "capn-z.h"

static void zmem(char *p, size_t n)
{
	if (p && n)
		memset(p, 0, n);
}

static int z_far_open(struct capn_segment *s, uint64_t val, size_t need,
		struct capn_segment **ps, char **pad)
{
	size_t off;
	struct capn_segment *seg;

	if (!s || !s->capn)
		return -1;
	off = (size_t) (U32(val) >> 3) * 8u;
	seg = lookup_segment(s->capn, s, U32(val >> 32));
	if (!seg)
		return -1;
	if (off > seg->len || seg->len - off < need) {
		if (off < seg->len)
			zmem(seg->data + off, seg->len - off);
		return 0;
	}
	*ps = seg;
	*pad = seg->data + off;
	return 1;
}

static size_t list_bytes(const capn_ptr *p)
{
	size_t n;

	if (p->len <= 0)
		return 0;
	if (p->type == CAPN_BIT_LIST)
		n = ((size_t) p->len + 7u) / 8u;
	else if (!mul_size((size_t) p->len, (size_t) p->datasz, &n))
		return 0;
	if (p->type == CAPN_BIT_LIST || p->datasz != 8) {
		if (n > (size_t) -1 - 7)
			return 0;
		n = (n + 7u) & ~(size_t) 7u;
	}
	return n;
}

/* A struct body that contains its own pointer word. */
static int z_bad_overlap(struct capn_segment *s, char *w, uint64_t val)
{
	int32_t off;
	int64_t next, last, wrel;
	uint32_t ds, ps;
	size_t n;

	if (!s || !s->data || (val & 3) != STRUCT_PTR)
		return 0;
	ps = U16(val >> 48);
	if (ps == 0)
		return 0;
	ds = (uint32_t) U16(val >> 32) * 8u;
	if ((size_t) ds > (size_t) -1 - 8u * (size_t) ps)
		return 1;
	n = (size_t) ds + 8u * (size_t) ps;
	off = (int32_t) ((int32_t) U32(val) >> 2);
	wrel = (int64_t) ((uintptr_t) (void *) w - (uintptr_t) (void *) s->data);
	next = wrel + ((int64_t) off + 1) * 8;
	if (next < 0)
		return 0;
	last = next + (int64_t) n;
	if (wrel >= next && wrel < last)
		return 1;
	return 0;
}

/* A slot the clear must refuse before it writes. */
static int z_imm_bad(struct capn_segment *s, char *sl)
{
	uint64_t val;
	unsigned k;
	struct capn_segment *seg;
	size_t off;

	if (!s || !bounds_ok(s, sl, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) sl);
	if (val == 0)
		return 0;
	if ((val & 3) == OTHER_PTR)
		return 1;
	k = (unsigned) (val & 7);
	if (k != FAR_PTR && k != DOUBLE_PTR)
		return 0;
	if (!s->capn)
		return 1;
	off = (size_t) (U32(val) >> 3) * 8u;
	seg = lookup_segment(s->capn, s, U32(val >> 32));
	if (!seg)
		return 1;
	if (k == FAR_PTR)
		return 0;
	if (off > seg->len || seg->len - off < 8)
		return 0;
	val = capn_flip64(*(uint64_t *) (seg->data + off));
	if ((val & 7) != FAR_PTR)
		return 1;
	off = (size_t) (U32(val) >> 3) * 8u;
	seg = lookup_segment(seg->capn, seg, U32(val >> 32));
	return seg ? 0 : 1;
}

static size_t z_list_n(uint64_t val);

/* 1 when this list body does not fit, so 1.4.0 faults in the clear. */
static int z_crash_slot(struct capn_segment *s, char *sl)
{
	uint64_t val;
	unsigned es;
	char *body;
	size_t n;

	if (!bounds_ok(s, sl, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) sl);
	if ((val & 3) != LIST_PTR)
		return 0;
	es = (unsigned) ((val >> 32) & 7);
	if (es == VOID_LIST || es == PTR_LIST || es == COMPOSITE_LIST)
		return 0;
	if ((val >> 35) == 0)
		return 0;
	n = z_list_n(val);
	body = sl;
	if (!n || !apply_offset(s, &body, val) || !bounds_ok(s, body, n))
		return 1;
	return 0;
}

/* 1 when one of this struct's pointer words is addr. */
/* 1 when an earlier struct's data words contain addr. */
static int z_data_covers(struct capn_segment *s, char *slot, char *addr)
{
	uint64_t sv;
	char *b;
	uint32_t ds;

	if (!bounds_ok(s, slot, 8) || !addr)
		return 0;
	sv = capn_flip64(*(uint64_t *) slot);
	if ((sv & 3) != STRUCT_PTR)
		return 0;
	ds = (uint32_t) U16(sv >> 32) * 8u;
	if (!ds)
		return 0;
	b = slot;
	if (!apply_offset(s, &b, sv) || !bounds_ok(s, b, ds))
		return 0;
	return addr >= b && addr < b + ds;
}

static size_t z_list_n(uint64_t val)
{
	uint32_t count = (uint32_t) (val >> 35);
	unsigned es = (unsigned) ((val >> 32) & 7);
	size_t n = 0;
	capn_ptr lp;

	if (es == COMPOSITE_LIST) {
		if (!mul_size((size_t) count, 8, &n))
			return 0;
		if (n > (size_t) -1 - 8)
			return 0;
		return n + 8;
	}
	if (es == PTR_LIST) {
		if (!mul_size((size_t) count, 8, &n))
			return 0;
		return n;
	}
	if (es == VOID_LIST)
		return 0;
	memset(&lp, 0, sizeof lp);
	lp.len = (int) count;
	if (es == BIT_1_LIST) {
		lp.type = CAPN_BIT_LIST;
	} else if (es == BYTE_1_LIST) {
		lp.type = CAPN_LIST;
		lp.datasz = 1;
	} else if (es == BYTE_2_LIST) {
		lp.type = CAPN_LIST;
		lp.datasz = 2;
	} else if (es == BYTE_4_LIST) {
		lp.type = CAPN_LIST;
		lp.datasz = 4;
	} else if (es == BYTE_8_LIST) {
		lp.type = CAPN_LIST;
		lp.datasz = 8;
	} else {
		return 0;
	}
	return list_bytes(&lp);
}

/* Two pointer-list words that name each other. */
static int z_two_list(struct capn_segment *s, char *w, uint64_t val)
{
	unsigned es;
	uint32_t count;
	char *body, *back;
	uint64_t ev;

	if ((val & 3) != LIST_PTR)
		return 0;
	es = (unsigned) ((val >> 32) & 7);
	if (es != PTR_LIST)
		return 0;
	count = (uint32_t) (val >> 35);
	if (count != 1)
		return 0;
	body = w;
	if (!apply_offset(s, &body, val) || !bounds_ok(s, body, 8))
		return 0;
	if (body == w)
		return 1;
	ev = capn_flip64(*(uint64_t *) body);
	if ((ev & 3) != LIST_PTR || ((ev >> 32) & 7) != PTR_LIST)
		return 0;
	if ((uint32_t) (ev >> 35) != 1)
		return 0;
	back = body;
	if (!apply_offset(s, &back, ev))
		return 0;
	return back == w;
}

static int z_throw_at(struct capn_segment *s, char *w, int depth);
static int z_walk(struct capn_segment *s, char *w, int depth,
		struct zctx *c, int deep);
static int zero_go(struct capn_segment *s, char *w, int depth, struct zctx *c);
static int z_forward(struct capn_segment *s, char *w, char *body,
		uint32_t datasz, int keep, int depth, struct zctx *c);
static int z_one(struct capn_segment *s, char *w, char *body, uint32_t datasz,
		int keep, int depth, struct zctx *c);
static int z_arm(struct capn_segment *s, char *w, int depth, struct zctx *c);
static int z_multi_go(struct capn_segment *s, char *sl, uint64_t sv,
		int depth, struct zctx *c);

#define CAPN_IN_CAPN
#include "capn-zone.c"
#undef CAPN_IN_CAPN
static int z_run(struct capn_segment *s, char *w, struct zctx *c);
static int z_overlap_word(struct capn_segment *s, char *w, uint64_t val,
		int keep, int depth, struct zctx *c, char **nw);

/* 0 when every child is done.
 * 1 when the tag word is already zero.
 * -1 when the walk fails.
 * A bad far returns -1 before any store.
 */
/* 1 when this composite list is rejected before any store. */
static int z_list_bad(struct capn_segment *s, char *sl)
{
	uint64_t val, tag;
	char *body;
	unsigned es;
	uint32_t el, ds, ps;
	size_t stride;
	int32_t off;

	if (!bounds_ok(s, sl, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) sl);
	if ((val & 3) != LIST_PTR)
		return 0;
	es = (unsigned) ((val >> 32) & 7);
	if (es != COMPOSITE_LIST)
		return 0;
	body = sl;
	if (!apply_offset(s, &body, val) || !bounds_ok(s, body, 8))
		return 0;
	tag = capn_flip64(*(uint64_t *) body);
	if ((tag & 3) != STRUCT_PTR)
		return 1;
	off = (int32_t) U32(tag) >> 2;
	if (off < 0 && off >= -16) {
		if (!U16(tag >> 48) && U16(tag >> 32) != 1)
			return 1;
		return 0;
	}
	el = (U32(tag) >> 2) & 0x1fffffffu;
	ds = (uint32_t) U16(tag >> 32) * 8u;
	ps = U16(tag >> 48);
	if ((size_t) ds > (size_t) -1 - 8u * (size_t) ps)
		return 1;
	stride = (size_t) ds + 8u * (size_t) ps;
	if (stride > 8 && el > (size_t) -1 / stride)
		return 1;
	if ((stride / 8) != 0 &&
	    el > 0x1fffffffu / (uint32_t) (stride / 8))
		return 1;
	return 0;
}

static int z_grid_apply(struct capn_segment *s, char *first, uint32_t rows,
		uint32_t cols, size_t stride, int depth, struct zctx *ctx)
{
	uint32_t rr, cc;
	int rc;

	if (!rows || !cols)
		return 0;
	for (rr = 0; rr < rows; rr++) {
		char *base = first + (size_t) rr * stride;

		for (cc = 0; cc < cols; cc++) {
			char *sl = base + 8u * (size_t) cc;

			if (z_crash_slot(s, sl))
				return 0;
			if (z_imm_bad(s, sl) || z_list_bad(s, sl))
				return -1;
		}
	}
	for (rr = 0; rr < rows; rr++) {
		char *base = first + (size_t) rr * stride;

		for (cc = 0; cc < cols; cc++) {
			char *sl = base + 8u * (size_t) cc;
			uint64_t sv = 0;
			int plain = 0;

			ctx->hold = 1;
			/* A one-pointer struct stays on the multi frame.
			 * Every other slot uses the general walk.
			 */
			if (bounds_ok(s, sl, 8)) {
				sv = capn_flip64(*(uint64_t *) sl);
				plain = (sv & 3) == STRUCT_PTR &&
					U16(sv >> 48) >= 1 &&
					(int32_t) U32(sv) >= 0;
			}
			if (plain) {
				ctx->bytes = (size_t) ctx->hold;
				rc = z_multi_go(s, sl, sv, depth + 1, ctx);
			} else
				rc = z_walk(s, sl, depth + 1, ctx, 0);
			ctx->hold = 0;
			if (rc < 0)
				return -1;
		}
	}
	return 0;
}

static int zero_struct(struct capn_segment *s, char *body,
		uint32_t datasz, uint32_t ptrs, int depth, struct zctx *c)
{
	size_t n;
	int rc;

	if ((size_t) datasz > (size_t) -1 - 8u * (size_t) ptrs)
		return -1;
	n = (size_t) datasz + 8u * (size_t) ptrs;
	if (n && !bounds_ok(s, body, n))
		return 0;
	if (ptrs) {
		char *first = body + datasz;
		uint32_t i;

		for (i = 0; i < ptrs; i++) {
			if (z_imm_bad(s, first + 8u * (size_t) i))
				return -1;
		}
		for (i = 0; i < ptrs; i++) {
			c->hold = 1;
			rc = zero_go(s, first + 8u * (size_t) i, depth + 1, c);
			c->hold = 0;
			if (rc < 0)
				return -1;
		}
	}
	zmem(body, n);
	return 1;
}

static int zero_list(struct capn_segment *s, char *tag, char *body,
		uint64_t val, int depth, struct zctx *c)
{
	uint32_t count = (uint32_t) (val >> 35);
	unsigned es = (unsigned) ((val >> 32) & 7);
	size_t n = 0;
	int rc;

	if (es == COMPOSITE_LIST) {
		uint64_t ctag;
		uint32_t el, datasz, ptrs;
		size_t words, stride, total;

		if (!mul_size((size_t) count, 8, &words) || !bounds_ok(s, body, 8))
			return -1;
		ctag = capn_flip64(*(uint64_t *) body);
		if ((ctag & 3) != STRUCT_PTR)
			return -1;
		/* A small negative offset on a data-only tag throws in C++ 1.4.0.
		 * One data word, or any pointer, faults and the list word is cleared.
		 */
		{
			int32_t off = (int32_t) U32(ctag) >> 2;

			if (off < 0 && off >= -16) {
				if (!U16(ctag >> 48) && U16(ctag >> 32) != 1)
					return -1;
				return 1;
			}
		}
		el = (U32(ctag) >> 2) & 0x1fffffffu;
		datasz = (uint32_t) U16(ctag >> 32) * 8u;
		ptrs = U16(ctag >> 48);
		if ((size_t) datasz > (size_t) -1 - 8u * (size_t) ptrs)
			return -1;
		stride = (size_t) datasz + 8u * (size_t) ptrs;
		if (stride > 8 && el > (size_t) -1 / stride)
			return -1;
		if ((stride / 8) != 0 && el > 0x1fffffffu / (uint32_t) (stride / 8))
			return -1;
		total = stride * (size_t) el;
		if (total && !bounds_ok(s, body + 8, total))
			return -1;
		if (ptrs && el) {
			rc = z_grid_apply(s, body + 8 + datasz, el, ptrs, stride,
					  depth, c);
			if (rc < 0)
				return -1;
		}
		zmem(body, total + 8);
		return 1;
	}
	if (es == PTR_LIST) {
		uint32_t i;

		if (z_two_list(s, tag ? tag : body, val))
			c->nest = 1;
		if (!mul_size((size_t) count, 8, &n))
			return -1;
		if (n && !bounds_ok(s, body, n)) {
			for (i = 0; i < count; i++) {
				char *sl = body + 8u * (size_t) i;
				uint64_t sv;

				if (!bounds_ok(s, sl, 8))
					break;
				sv = capn_flip64(*(uint64_t *) sl);
				if ((sv & 3) == OTHER_PTR)
					return -1;
			}
			return 0;
		}
		if (count) {
			rc = z_grid_apply(s, body, count, 1, 8, depth, c);
			if (rc < 0)
				return -1;
		}
		zmem(body, n);
		return 1;
	}
	if (es == VOID_LIST)
		return 1;
	if (es != BIT_1_LIST && es != BYTE_1_LIST && es != BYTE_2_LIST &&
	    es != BYTE_4_LIST && es != BYTE_8_LIST)
		return -1;
	n = z_list_n(val);
	if (n && !bounds_ok(s, body, n))
		return 0;
	zmem(body, n);
	return 1;
}

static int z_by_tag(struct capn_segment *s, char *body, uint64_t tag,
		int depth, struct zctx *c)
{
	uint32_t ds, ps;

	if ((tag & 3) == STRUCT_PTR) {
		if (U32(tag >> 32) == 0)
			return 0;
		ds = (uint32_t) U16(tag >> 32) * 8u;
		ps = U16(tag >> 48);
		if (ps == 0) {
			if (ds && bounds_ok(s, body, ds))
				zmem(body, ds);
			else if (ds && s && s->data && body >= s->data &&
			    (size_t) (body - s->data) < s->len) {
				size_t have = s->len - (size_t) (body - s->data);

				zmem(body, ds < have ? ds : have);
			}
			return 0;
		}
		if (depth >= ZBUDGET)
			return z_run(s, body, c);
		return zero_struct(s, body, ds, ps, depth, c) < 0 ? -1 : 0;
	}
	if ((tag & 3) == LIST_PTR) {
		size_t need;
		int rc;

		if (depth >= ZBUDGET)
			return z_run(s, body, c) < 0 ? -1 : 0;
		rc = zero_list(s, NULL, body, tag, depth, c);
		if (rc < 0)
			return -1;
		if (rc == 0) {
			need = z_list_n(tag);
			if (need && s && s->data && body >= s->data &&
			    (size_t) (body - s->data) < s->len) {
				size_t have = s->len - (size_t) (body - s->data);

				zmem(body, need < have ? need : have);
			}
		}
		return 0;
	}
	return -1;
}

/* The body starts outside the segment.
 * No byte of that body is written.
 */
static int z_outside(struct capn_segment *s, char *w, uint64_t val,
		int depth, struct zctx *c)
{
	(void) s;
	(void) w;
	(void) val;
	(void) depth;
	(void) c;
	return 0;
}

/* 1 when c->es and c->ew name the next far word.
 * 0 when this double-far is done.
 * -1 before any byte changes when the landing is not a far.
 */
static void z_clear_pad(struct capn_segment *ps, char *pad, char *w, int keep)
{
	if (bounds_ok(ps, pad, 16))
		zmem(pad, 16);
	else
		zmem(pad, 8);
	if (!keep)
		zmem(w, 8);
}

static int z_dfar(struct capn_segment *s, char *w, uint64_t val, int depth,
		struct zctx *c, int keep)
{
	struct capn_segment *ps, *seg;
	char *pad, *content;
	uint64_t far, tag, cv;
	size_t off;
	int fr, rc;

	fr = z_far_open(s, val, 8, &ps, &pad);
	if (fr < 0)
		return -1;
	if (fr == 0) {
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	far = capn_flip64(*(uint64_t *) pad);
	if ((far & 7) != FAR_PTR && (far & 7) != DOUBLE_PTR)
		return -1;
	if (!bounds_ok(ps, pad + 8, 8)) {
		if ((far & 7) == FAR_PTR || (far & 7) == DOUBLE_PTR) {
			struct capn_segment *ts;

			ts = lookup_segment(ps->capn, ps, U32(far >> 32));
			if (!ts)
				return -1;
		}
		zmem(pad, 8);
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	tag = capn_flip64(*(uint64_t *) (pad + 8));
	if ((tag & 7) == FAR_PTR || (tag & 7) == DOUBLE_PTR)
		return -1;
	/* A double-far tag of other faults before the pad is stored. */
	if ((tag & 3) == OTHER_PTR)
		return -1;
	/* An empty struct tag clears the pad and leaves the target. */
	if ((tag & 3) == STRUCT_PTR && U32(tag >> 32) == 0) {
		z_clear_pad(ps, pad, w, keep);
		return 0;
	}
	off = (size_t) (U32(far) >> 3) * 8u;
	seg = lookup_segment(ps->capn, ps, U32(far >> 32));
	if (!seg)
		return -1;
	if (off > seg->len || seg->len - off < 8) {
		if (off < seg->len)
			zmem(seg->data + off, seg->len - off);
		z_clear_pad(ps, pad, w, keep);
		return 0;
	}
	content = seg->data + off;
	cv = capn_flip64(*(uint64_t *) content);
	/* Data that looks like a far is still the object body.
	 * A pointer-shaped landing stays on this walk.
	 */
	{
		unsigned es = (unsigned) ((tag >> 32) & 7);
		int data_word = ((tag & 3) == STRUCT_PTR && U16(tag >> 48) == 0) ||
			((tag & 3) == LIST_PTR && es != PTR_LIST &&
			 es != COMPOSITE_LIST);

		if (!data_word &&
		    ((cv & 7) == FAR_PTR || (cv & 7) == DOUBLE_PTR)) {
			z_clear_pad(ps, pad, w, keep);
			if (content == w || content == pad)
				return 0;
			c->es = seg;
			c->ew = content;
			return 1;
		}
	}
	rc = z_by_tag(seg, content, tag, depth, c);
	if (rc < 0)
		return -1;
	zmem(pad, 16);
	if (!keep)
		zmem(w, 8);
	return 0;
}

/* 2: *ns,*nw is the next word of this chain.
 * 0: the object is finished.
 * -1: the walk failed.
 */
static int z_multi(struct capn_segment *s, char *w, char *body, uint64_t val,
		int depth, struct zctx *c);
static int z_struct_step(struct capn_segment *s, char *w, uint64_t val,
		struct zctx *c, struct capn_segment **ns, char **nw, int keep,
		int depth)
{
	char *body, *slot, *obj;
	uint32_t ds, ps, i;
	size_t n, objn;
	uint64_t cv;
	int rc;

	if (U32(val >> 32) == 0) {
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	if (z_bad_overlap(s, w, val)) {
		char *nxt = NULL;
		int ov;

		ov = z_overlap_word(s, w, val, 0, ZBUDGET, c, &nxt);
		if (ov == 2) {
			*ns = s;
			*nw = nxt;
		}
		return ov;
	}
	body = w;
	ds = (uint32_t) U16(val >> 32) * 8u;
	ps = U16(val >> 48);
	if ((size_t) ds > (size_t) -1 - 8u * (size_t) ps)
		return -1;
	n = (size_t) ds + 8u * (size_t) ps;
	if (!apply_offset(s, &body, val))
		return z_outside(s, w, val, ZBUDGET, c);
	if (ps == 0) {
		if (ds && !(n && !bounds_ok(s, body, n)))
			zmem(body, ds);
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	if (n && !bounds_ok(s, body, n)) {
		uint32_t bi;

		for (bi = 0; bi < ps; bi++) {
			char *sl = body + ds + 8u * (size_t) bi;

			if (!bounds_ok(s, sl, 8))
				break;
			if (z_imm_bad(s, sl))
				return -1;
		}
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	if (ps > 1 && depth < ZBUDGET) {
		c->bytes = (size_t) keep;
		return z_multi(s, w, body, val, depth, c);
	}
	if (ps == 1) {
		char *one = body + ds;
		int covers = 0;
		int at_one = 0;
		int at_w = 0;

		/* The child tag is decoded once for the overlap tests. */
		if (bounds_ok(s, one, 8)) {
			uint64_t sv = capn_flip64(*(uint64_t *) one);

			if ((sv & 3) == STRUCT_PTR) {
				uint32_t pds = (uint32_t) U16(sv >> 32) * 8u;
				uint32_t pps = U16(sv >> 48);

				if ((size_t) pds <=
				    (size_t) -1 - 8u * (size_t) pps) {
					size_t pn = (size_t) pds +
						8u * (size_t) pps;
					char *b = one;

					if (pn && apply_offset(s, &b, sv) &&
					    bounds_ok(s, b, pn)) {
						uint32_t pi;

						covers = w >= b && w < b + pn;
						for (pi = 0; pi < pps; pi++) {
							char *slot = b + pds +
								8u * (size_t) pi;

							if (slot == one)
								at_one = 1;
							if (slot == w)
								at_w = 1;
						}
					}
				}
			}
		}
		if (covers && at_one) {
			uint64_t cv = capn_flip64(*(uint64_t *) one);

			if (U16(cv >> 48) > 1) {
				if (ds)
					zmem(body, ds);
				if (!keep)
					zmem(w, 8);
				return -1;
			}
			{
				char *cb = one;
				uint32_t cds = (uint32_t) U16(cv >> 32) * 8u;

				if (apply_offset(s, &cb, cv) &&
				    bounds_ok(s, cb, (size_t) cds + 8u))
					zmem(cb, (size_t) cds + 8u);
			}
			return 0;
		}
		if (covers && at_w && depth < ZBUDGET) {
			if (ds)
				zmem(body, ds);
			if (!keep)
				zmem(w, 8);
			*ns = s;
			*nw = one;
			return 2;
		}
		if (covers && !at_w) {
			c->hold = 1;
			rc = zero_go(s, one, depth + 1, c);
			c->hold = 0;
			if (rc < 0)
				return -1;
			if (capn_flip64(*(uint64_t *) w) == 0)
				return 0;
			if (ds)
				zmem(body, ds);
			zmem(one, 8);
			if (!keep)
				zmem(w, 8);
			return 0;
		}
		if (depth >= ZBUDGET) {
			if (ds)
				zmem(body, ds);
			if (!keep)
				zmem(w, 8);
			*ns = s;
			*nw = one;
			return 2;
		}
		rc = z_forward(s, w, body, ds, keep, depth, c);
		if (rc == 2) {
			*ns = s;
			*nw = c->ew;
		}
		return rc;
	}
	cv = 0;
	slot = NULL;
	for (i = 0; i < ps; i++) {
		char *sl = body + ds + 8u * (size_t) i;
		uint64_t sv;
		unsigned k;

		if (!bounds_ok(s, sl, 8))
			continue;
		sv = capn_flip64(*(uint64_t *) sl);
		if (sv == 0)
			continue;
		k = (unsigned) (sv & 7);
		if (k == FAR_PTR || k == DOUBLE_PTR ||
		    ((sv & 3) == LIST_PTR) ||
		    ((sv & 3) == STRUCT_PTR && U16(sv >> 48) != 0)) {
			if (!slot) {
				slot = sl;
				cv = sv;
			}
		}
	}
	obj = NULL;
	objn = 0;
	if (slot && (cv & 3) == STRUCT_PTR && U16(cv >> 48) != 0) {
		uint32_t ods = (uint32_t) U16(cv >> 32) * 8u;
		uint32_t ops = U16(cv >> 48);

		obj = slot;
		if (apply_offset(s, &obj, cv) &&
		    (size_t) ods <= (size_t) -1 - 8u * (size_t) ops)
			objn = (size_t) ods + 8u * (size_t) ops;
		else
			obj = NULL;
	}
	for (i = 0; i < ps; i++) {
		char *sl = body + ds + 8u * (size_t) i;
		uint64_t sv;

		if (slot && sl == slot)
			continue;
		if (!bounds_ok(s, sl, 8))
			continue;
		sv = capn_flip64(*(uint64_t *) sl);
		if (sv == 0)
			continue;
		if (obj && sl >= obj && sl < obj + objn)
			continue;
		rc = z_run(s, sl, c);
		if (rc < 0)
			return -1;
	}
	if (capn_flip64(*(uint64_t *) w) == 0)
		return 0;
	if (slot) {
		if (ds)
			zmem(body, ds);
		for (i = 0; i < ps; i++) {
			char *sl = body + ds + 8u * (size_t) i;

			if (sl == slot)
				continue;
			if (obj && sl >= obj && sl < obj + objn)
				continue;
			zmem(sl, 8);
		}
		if (!(obj && w >= obj && w < obj + objn))
			if (!keep)
				zmem(w, 8);
		*ns = s;
		*nw = slot;
		return 2;
	}
	zmem(body, n);
	if (!keep)
		zmem(w, 8);
	return 0;
}

static int z_list_step(struct capn_segment *s, char *w, uint64_t val,
		struct zctx *c, struct capn_segment **ns, char **nw)
{
	uint32_t count = (uint32_t) (val >> 35);
	unsigned es = (unsigned) ((val >> 32) & 7);
	char *body, *tail, *obj;
	size_t n = 0, objn;
	uint32_t i;
	int rc;

	body = w;
	if (es == VOID_LIST || (es != COMPOSITE_LIST && count == 0)) {
		zmem(w, 8);
		return 0;
	}
	if (!apply_offset(s, &body, val))
		return z_outside(s, w, val, ZBUDGET, c);
	if (es != PTR_LIST && es != COMPOSITE_LIST) {
		rc = zero_list(s, w, body, val, 0, c);
		if (rc < 0)
			return -1;
		if (capn_flip64(*(uint64_t *) w) != 0)
			zmem(w, 8);
		return 0;
	}
	if (es == COMPOSITE_LIST) {
		uint64_t ctag;
		uint32_t el, datasz, ptrs;
		char *slot;
		uint64_t sv;
		int32_t off;

		/* One struct, no data, one pointer.
		 * The pointer is the next object.
		 * The tag and the list word are cleared here.
		 * The walk then continues at that pointer.
		 * That keeps a long chain in this loop.
		 */
		if (bounds_ok(s, body, 16)) {
			ctag = capn_flip64(*(uint64_t *) body);
			el = (U32(ctag) >> 2) & 0x1fffffffu;
			datasz = (uint32_t) U16(ctag >> 32) * 8u;
			ptrs = U16(ctag >> 48);
			slot = body + 8;
			if ((ctag & 3) == STRUCT_PTR && el == 1 && datasz == 0 &&
			    ptrs == 1 && bounds_ok(s, slot, 8)) {
				sv = capn_flip64(*(uint64_t *) slot);
				off = (int32_t) ((int32_t) U32(sv) >> 2);
				if (sv == 0 || slot == w || (sv & 3) == OTHER_PTR ||
				    ((sv & 7) != FAR_PTR &&
				     (sv & 7) != DOUBLE_PTR && off < 0)) {
					rc = zero_list(s, w, body, val, ZBUDGET, c);
					if (rc < 0)
						return -1;
					if (capn_flip64(*(uint64_t *) w) != 0)
						zmem(w, 8);
					return 0;
				}
				zmem(body, 8);
				zmem(w, 8);
				*ns = s;
				*nw = slot;
				return 2;
			}
		}
		rc = zero_list(s, w, body, val, ZBUDGET, c);
		if (rc < 0)
			return -1;
		if (capn_flip64(*(uint64_t *) w) != 0)
			zmem(w, 8);
		return 0;
	}
	if (z_two_list(s, w, val))
		c->nest = 1;
	if (!mul_size((size_t) count, 8, &n) || (n && !bounds_ok(s, body, n)))
		return -1;
	for (i = 0; i < count; i++) {
		if (body + 8u * (size_t) i == w) {
			c->nest = 1;
			rc = zero_go(s, w, 0, c);
			if (rc < 0)
				return -1;
			return rc;
		}
	}
	tail = NULL;
	obj = NULL;
	objn = 0;
	for (i = 0; i < count; i++) {
		char *sl = body + 8u * (size_t) i;
		uint64_t sv;
		unsigned k;

		sv = capn_flip64(*(uint64_t *) sl);
		if (sv == 0)
			continue;
		if ((sv & 3) == STRUCT_PTR && U16(sv >> 48) > 1) {
			char *cb = sl;
			uint32_t cds, cps;
			size_t cn;

			if (apply_offset(s, &cb, sv)) {
				cds = (uint32_t) U16(sv >> 32) * 8u;
				cps = U16(sv >> 48);
				if ((size_t) cds <= (size_t) -1 - 8u * (size_t) cps)
					cn = (size_t) cds + 8u * (size_t) cps;
				else
					cn = 0;
				if (cn && w >= cb && w < cb + cn) {
					int prev = c->nest;

					c->nest = 1;
					rc = zero_go(s, sl, 0, c);
					c->nest = prev;
					if (rc < 0)
						return -1;
					continue;
				}
			}
		}
		k = (unsigned) (sv & 7);
		if (!tail && (k == FAR_PTR || k == DOUBLE_PTR ||
			      (sv & 3) == LIST_PTR ||
			      ((sv & 3) == STRUCT_PTR && U16(sv >> 48) != 0))) {
			tail = sl;
			if ((sv & 3) == STRUCT_PTR) {
				uint32_t ods = (uint32_t) U16(sv >> 32) * 8u;
				uint32_t ops = U16(sv >> 48);

				obj = sl;
				if (apply_offset(s, &obj, sv) &&
				    (size_t) ods <= (size_t) -1 - 8u * (size_t) ops)
					objn = (size_t) ods + 8u * (size_t) ops;
				else
					obj = NULL;
			} else if ((sv & 3) == LIST_PTR) {
				obj = sl;
				if (!apply_offset(s, &obj, sv))
					obj = NULL;
			}
			continue;
		}
		if (obj && sl >= obj && sl < obj + (objn ? objn : 8))
			continue;
		if (tail && capn_flip64(*(uint64_t *) tail) == sv &&
		    (sv & 3) == LIST_PTR)
			continue;
		if (tail && ((sv & 3) == LIST_PTR || (sv & 3) == STRUCT_PTR)) {
			uint64_t tv = capn_flip64(*(uint64_t *) tail);
			char *ta = tail;
			char *sa = sl;

			if ((tv & 3) == (sv & 3) &&
			    apply_offset(s, &ta, tv) && apply_offset(s, &sa, sv) &&
			    ta == sa)
				continue;
		}
		rc = z_run(s, sl, c);
		if (rc < 0)
			return -1;
	}
	if (tail) {
		for (i = 0; i < count; i++) {
			char *sl = body + 8u * (size_t) i;

			if (sl == tail)
				continue;
			if (obj && sl >= obj && sl < obj + (objn ? objn : 8))
				continue;
			zmem(sl, 8);
		}
		zmem(w, 8);
		*ns = s;
		*nw = tail;
		return 2;
	}
	zmem(body, n);
	zmem(w, 8);
	return 0;
}

/* 1 when w is a far whose landing is another far.
 * 2 when that landing is w itself.
 * 0 when the chain ends at an object or a short pad.
 */
static int z_step_far(struct capn_segment *s, char *w,
		struct capn_segment **ns, char **nw)
{
	uint64_t val, far;
	unsigned k;
	size_t off;
	struct capn_segment *seg;
	char *pad;

	if (!s || !s->capn || !bounds_ok(s, w, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) w);
	k = (unsigned) (val & 7);
	if (k != FAR_PTR && k != DOUBLE_PTR)
		return 0;
	off = (size_t) (U32(val) >> 3) * 8u;
	seg = lookup_segment(s->capn, s, U32(val >> 32));
	if (!seg || off > seg->len || seg->len - off < 8)
		return 0;
	pad = seg->data + off;
	if (k == FAR_PTR && pad == w)
		return 2;
	if (k == DOUBLE_PTR) {
		if (!bounds_ok(seg, pad, 16))
			return 0;
		far = capn_flip64(*(uint64_t *) pad);
		if ((far & 7) != FAR_PTR && (far & 7) != DOUBLE_PTR)
			return 0;
		off = (size_t) (U32(far) >> 3) * 8u;
		seg = lookup_segment(seg->capn, seg, U32(far >> 32));
		if (!seg || off > seg->len || seg->len - off < 8)
			return 0;
		pad = seg->data + off;
		if (pad == w)
			return 0;
	}
	if (!bounds_ok(seg, pad, 8))
		return 0;
	far = capn_flip64(*(uint64_t *) pad);
	*ns = seg;
	*nw = pad;
	if ((far & 7) != FAR_PTR && (far & 7) != DOUBLE_PTR)
		return 0;
	return 1;
}

/* Far hops that fault a recursive clear on this stack.
 * 757 is the first fault on a 64 KiB stack.
 * Each further 64 KiB holds 820 more hops.
 */
static int z_far_limit(void)
{
#if !defined(__KERNEL__) && !defined(_MSC_VER)
	struct rlimit rl;
	unsigned long kb, lim;

	if (syscall(SYS_getrlimit, RLIMIT_STACK, &rl) != 0)
		return 100000000;
	if (rl.rlim_cur == RLIM_INFINITY)
		return 100000000;
	kb = (unsigned long) (rl.rlim_cur / 1024ul);
	if (kb <= 64)
		return 757;
	lim = 757ul + (kb - 64ul) * 820ul / 64ul;
	if (lim > 100000000ul)
		return 100000000;
	return (int) lim;
#else
	return 100000000;
#endif
}

/* 1 when this far chain must fail before any store.
 * 0 when *os and *ow name the first word after the far words.
 */
static int z_far_bad(struct capn_segment *s, char *w,
		struct capn_segment **os, char **ow)
{
	struct capn_segment *start = s;
	struct capn_segment *ns = s;
	struct capn_segment *mark_s = s;
	char *home = w;
	char *nw = w;
	char *mark_w = w;
	int n = 0;
	int st = 0;

	*os = s;
	*ow = w;
	while (n < ZSTEPS) {
		st = z_step_far(ns, nw, &ns, &nw);
		if (st != 1)
			break;
		n++;
		if (ns == start && nw == home)
			return 1;
		/* A cycle that misses the first word still faults. */
		if (ns == mark_s && nw == mark_w)
			return 1;
		if ((n & (n - 1)) == 0) {
			mark_s = ns;
			mark_w = nw;
		}
	}
	if (n >= 757 && n >= z_far_limit())
		return 1;
	if (st == 2)
		return 1;
	if (st != 0)
		return 0;
	*os = ns;
	*ow = nw;
	return 0;
}

/* 2 when the chain dies on a far whose pad is that same word.
 * 1 when the far words form a cycle.
 * 0 when the chain reaches an object.
 */
static int z_far_shape(struct capn_segment *s, char *w)
{
	struct capn_segment *ss, *fs;
	char *slow, *fast;
	int st, i;

	st = z_step_far(s, w, &ss, &slow);
	if (st != 1)
		return st;
	fs = ss;
	fast = slow;
	for (i = 0; i < ZSTEPS; i++) {
		st = z_step_far(ss, slow, &ss, &slow);
		if (st != 1)
			return st;
		st = z_step_far(fs, fast, &fs, &fast);
		if (st != 1)
			return st;
		st = z_step_far(fs, fast, &fs, &fast);
		if (st != 1)
			return st;
		if (slow == fast && ss == fs)
			return 1;
	}
	return 0;
}

/* Far words stay until the landing has finished.
 * A fault in that landing leaves every far word alone.
 * A finished landing clears each far word that led to it.
 */
static void z_clear_fars(struct capn_segment *s, char *w)
{
	char *start = w;
	int n = 0;

	while (s && w && n++ < ZSTEPS) {
		uint64_t val;
		unsigned k;
		size_t off;
		struct capn_segment *seg;
		char *pad;

		if (!bounds_ok(s, w, 8))
			return;
		val = capn_flip64(*(uint64_t *) w);
		k = (unsigned) (val & 7);
		if (k != FAR_PTR && k != DOUBLE_PTR)
			return;
		if (!s->capn)
			return;
		off = (size_t) (U32(val) >> 3) * 8u;
		seg = lookup_segment(s->capn, s, U32(val >> 32));
		zmem(w, 8);
		if (!seg || off > seg->len || seg->len - off < 8)
			return;
		pad = seg->data + off;
		if (pad == start || pad == w)
			return;
		if (!bounds_ok(seg, pad, 8) ||
		    capn_flip64(*(uint64_t *) pad) == 0)
			return;
		s = seg;
		w = pad;
	}
}

/* Shared far, double-far and capability returns.
 * 2: the caller continues at c->es, c->ew.
 * 1: the word is a struct or a list.
 * 0: this word is finished.
 * -1: the walk failed.
 */
static int z_hop(struct capn_segment *s, char *w, uint64_t val, int depth,
		struct zctx *c, int keep, int deep)
{
	struct capn_segment *ps;
	char *pad;
	int fr, rc;
	unsigned k;

	k = (unsigned) (val & 7);
	if (k == FAR_PTR) {
		fr = z_far_open(s, val, 8, &ps, &pad);
		if (fr < 0)
			return -1;
		if (fr == 0) {
			if (!keep)
				zmem(w, 8);
			return 0;
		}
		if (pad == w)
			return -1;
		if (capn_flip64(*(uint64_t *) pad) == 0) {
			if (!keep)
				zmem(w, 8);
			return 0;
		}
		val = capn_flip64(*(uint64_t *) pad);
		if ((val & 7) == FAR_PTR || (val & 7) == DOUBLE_PTR) {
			if (!keep)
				zmem(w, 8);
			c->es = ps;
			c->ew = pad;
			return 2;
		}
		if (deep) {
			/* The landing is the next object.
			 * Continuing here keeps a long far chain in this loop.
			 */
			if (!keep)
				zmem(w, 8);
			c->es = ps;
			c->ew = pad;
			return 2;
		}
		rc = zero_go(ps, pad, depth + 1, c);
		if (rc < 0)
			return -1;
		zmem(pad, 8);
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	if (k == DOUBLE_PTR) {
		fr = z_dfar(s, w, val, deep ? ZBUDGET : depth + 1, c, keep);
		if (fr < 0)
			return -1;
		if (fr > 0)
			return 2;
		return 0;
	}
	if ((val & 3) == OTHER_PTR)
		return -1;
	return 1;
}

static int z_rest(struct capn_segment *s, char *w, char *body, uint64_t val,
		int depth, struct zctx *c, int keep);
static char *z_at(struct capn_segment *s, char *p, uint64_t val);

/* One loop covers a shallow frame and the iterative tail.
 * deep is 1 once the frame budget is spent.
 * A nested cycle at that point returns -1 and stores nothing.
 */
static int z_walk(struct capn_segment *s, char *w, int depth,
		struct zctx *c, int deep)
{
	char *origin = w;
	struct capn_segment *os = s;
	int moved = 0;

	if (!deep && depth >= ZBUDGET) {
		if (c->nest)
			return -1;
		deep = 1;
	}
	if (!deep) {
		int shape = z_far_shape(s, w);

		if (shape == 2)
			return -1;
		/* A far cycle faults in 1.4.0 and in the lease.
		 * Nothing is stored.
		 */
		if (shape == 1)
			return -1;
	}
	for (;;) {
		uint64_t val;
		struct capn_segment *ps = s;
		char *nw = NULL;
		int rc;
		int keep = 0;

		if (deep) {
			if (++c->steps > ZSTEPS)
				return -1;
			if (!bounds_ok(s, w, 8))
				return 0;
		} else {
			keep = c->hold;
			c->hold = 0;
			if (!bounds_ok(s, w, 8))
				return 0;
			if (++c->steps > ZSTEPS)
				return -1;
		}
		val = capn_flip64(*(uint64_t *) w);
		if (val == 0) {
			if (moved)
				z_clear_fars(os, origin);
			return 0;
		}
		if (moved && w == origin && (!deep || s == os)) {
			z_clear_fars(os, origin);
			return 0;
		}
		moved = 1;
		if (((unsigned) (val & 7) == FAR_PTR ||
		     (unsigned) (val & 7) == DOUBLE_PTR ||
		     (val & 3) == OTHER_PTR))
			rc = z_hop(s, w, val, deep ? ZBUDGET : depth, c,
					keep, deep);
		else
			rc = 1;
		if (rc == 2) {
			s = c->es;
			w = c->ew;
			continue;
		}
		if (rc != 1) {
			if (rc == 0 && moved)
				z_clear_fars(os, origin);
			return rc;
		}
		if ((val & 3) == STRUCT_PTR) {
			rc = z_struct_step(s, w, val, c, &ps, &nw, keep,
					deep ? ZBUDGET : depth);
			if (rc == 2) {
				s = ps;
				w = nw;
				continue;
			}
			if (!deep && rc == 0 && moved)
				z_clear_fars(os, origin);
			return rc;
		}
		if (deep) {
			rc = z_list_step(s, w, val, c, &ps, &nw);
			if (rc == 2) {
				s = ps;
				w = nw;
				continue;
			}
			return rc;
		}
		{
			char *body = z_at(s, w, val);

			if (!body)
				return z_outside(s, w, val, depth, c);
			return z_rest(s, w, body, val, depth, c, keep);
		}
	}
}

static int z_run(struct capn_segment *s, char *w, struct zctx *c)
{
	return z_walk(s, w, ZBUDGET, c, 1);
}

/* A list clears here. */
static int z_rest(struct capn_segment *s, char *w, char *body, uint64_t val,
		int depth, struct zctx *c, int keep)
{
	unsigned es = (unsigned) ((val >> 32) & 7);
	int rc;

	if (es == VOID_LIST ||
	    (es != COMPOSITE_LIST && (val >> 35) == 0)) {
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	rc = zero_list(s, w, body, val, depth, c);
	if (rc < 0)
		return -1;
	if (!keep && capn_flip64(*(uint64_t *) w) != 0)
		zmem(w, 8);
	return 0;
}

static int z_multi(struct capn_segment *s, char *w, char *body, uint64_t val,
		int depth, struct zctx *c)
{
	uint32_t datasz = (uint32_t) U16(val >> 32) * 8u;
	uint32_t ptrs = U16(val >> 48);
	uint32_t i;
	int keep = (int) c->bytes;
	size_t n = (size_t) datasz + 8u * (size_t) ptrs;

	for (i = 0; i < ptrs; i++) {
		char *sl = body + datasz + 8u * (size_t) i;
		uint32_t j;
		int covered = 0;

		for (j = 0; j < i; j++) {
			if (z_data_covers(s, body + datasz + 8u * (size_t) j, sl))
				covered = 1;
		}
		if (covered)
			continue;
		if (z_imm_bad(s, sl) || z_list_bad(s, sl))
			return -1;
	}
	for (i = 0; i < ptrs; i++) {
		int rc;
		char *sl = body + datasz + 8u * (size_t) i;
		uint64_t sv;
		int prev;

		c->hold = 1;
		prev = c->nest;
		sv = 0;
		if (bounds_ok(s, sl, 8)) {
			sv = capn_flip64(*(uint64_t *) sl);
			if ((sv & 3) == STRUCT_PTR && U16(sv >> 48) > 1) {
				char *cb = sl;

				if (apply_offset(s, &cb, sv)) {
					uint32_t cds = (uint32_t) U16(sv >> 32) * 8u;
					uint32_t cps = U16(sv >> 48);
					size_t cn = (size_t) cds + 8u * (size_t) cps;

					if (cn && w >= cb && w < cb + cn)
						c->nest = 1;
				}
			}
		}
		/* A one-pointer child stays in the spine frame.
		 * A multi-pointer struct uses the same multi walk.
		 * Far words and overlapping objects take the full walk.
		 */
		if ((sv & 3) == STRUCT_PTR && U16(sv >> 48) <= 1)
			rc = z_arm(s, sl, depth + 1, c);
		else if ((sv & 3) == STRUCT_PTR && U16(sv >> 48) > 1) {
			if (++c->steps > ZSTEPS)
				return -1;
			c->bytes = 1;
			rc = z_multi_go(s, sl, sv, depth + 1, c);
		} else
			rc = zero_go(s, sl, depth + 1, c);
		c->nest = prev;
		c->hold = 0;
		if (rc < 0)
			return -1;
	}
	if (capn_flip64(*(uint64_t *) w) == 0)
		return 0;
	if (n && bounds_ok(s, body, n))
		zmem(body, n);
	if (!keep)
		zmem(w, 8);
	return 0;
}

/* A plain multi-pointer struct stays on this walk.
 * Anything overlapping or out of range uses the full walk.
 */
/* A plain multi-pointer struct uses the multi walk.
 * A negative offset or a non-struct child uses the full walk.
 */
static int z_multi_go(struct capn_segment *s, char *sl, uint64_t sv,
		int depth, struct zctx *c)
{
	char *cb = sl;
	uint32_t cds, cps, i;
	size_t cn;

	if (depth >= ZBUDGET || (int32_t) U32(sv) < 0)
		return z_walk(s, sl, depth, c, 0);
	cds = (uint32_t) U16(sv >> 32) * 8u;
	cps = U16(sv >> 48);
	if ((size_t) cds > (size_t) -1 - 8u * (size_t) cps ||
	    !apply_offset(s, &cb, sv))
		return z_walk(s, sl, depth, c, 0);
	cn = (size_t) cds + 8u * (size_t) cps;
	if (!cn || !bounds_ok(s, cb, cn))
		return z_walk(s, sl, depth, c, 0);
	for (i = 0; i < cps; i++) {
		uint64_t cv = capn_flip64(*(uint64_t *) (cb + cds +
					8u * (size_t) i));

		if (cv != 0 && ((cv & 3) != STRUCT_PTR ||
		    (int32_t) U32(cv) < 0))
			return z_walk(s, sl, depth, c, 0);
	}
	return z_multi(s, sl, cb, sv, depth, c);
}

static char *z_at(struct capn_segment *s, char *p, uint64_t val)
{
	int32_t off;
	int64_t rel, next;

	if (!s || !s->data || !p)
		return NULL;
	off = (int32_t) ((int32_t) U32(val) >> 2);
	rel = (int64_t) ((uintptr_t) (void *) p - (uintptr_t) (void *) s->data);
	next = rel + ((int64_t) off + 1) * 8;
	if (next < 0 || (uint64_t) next > s->len)
		return NULL;
	return s->data + (size_t) next;
}

/* 2 when *nw is the next word of a one-pointer cycle.
 * 0 when this word is finished.
 * A fitting multi-pointer cycle stays on the C stack.
 */
/* 1 when this pointer word throws before any of its bytes change. */
static int z_slot_throw(struct capn_segment *s, char *sl, int depth)
{
	uint64_t v, tag;
	unsigned k;
	struct capn_segment *seg;
	size_t off;
	char *pad, *body;
	uint32_t ds, ps, i;

	if (depth > 8 || !s || !bounds_ok(s, sl, 8))
		return 0;
	v = capn_flip64(*(uint64_t *) sl);
	if (v == 0)
		return 0;
	if ((v & 3) == OTHER_PTR)
		return U32(v) != OTHER_PTR;
	k = (unsigned) (v & 7);
	if (k == FAR_PTR || k == DOUBLE_PTR) {
		if (!s->capn)
			return 1;
		seg = lookup_segment(s->capn, s, U32(v >> 32));
		if (!seg)
			return 1;
		off = (size_t) (U32(v) >> 3) * 8u;
		if (k != DOUBLE_PTR)
			return 0;
		if (off > seg->len || seg->len - off < 16)
			return 0;
		pad = seg->data + off;
		tag = capn_flip64(*(uint64_t *) (pad + 8));
		if ((tag & 3) == OTHER_PTR)
			return 1;
		if ((tag & 7) == FAR_PTR || (tag & 7) == DOUBLE_PTR)
			return 1;
		return 0;
	}
	if ((v & 3) != STRUCT_PTR || U32(v >> 32) == 0)
		return 0;
	body = sl;
	if (!apply_offset(s, &body, v))
		return 0;
	ds = (uint32_t) U16(v >> 32) * 8u;
	ps = U16(v >> 48);
	for (i = 0; i < ps; i++) {
		char *slot = body + ds + 8u * (size_t) i;

		if (!bounds_ok(s, slot, 8))
			break;
		if (z_slot_throw(s, slot, depth + 1))
			return 1;
	}
	return 0;
}

static int z_overlap_word(struct capn_segment *s, char *w, uint64_t val,
		int keep, int depth, struct zctx *c, char **nw)
{
	uint32_t ds, ps;
	size_t n;
	char *body;

	ds = (uint32_t) U16(val >> 32) * 8u;
	ps = U16(val >> 48);
	body = z_at(s, w, val);
	if ((size_t) ds > (size_t) -1 - 8u * (size_t) ps) {
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	n = (size_t) ds + 8u * (size_t) ps;
	if (ps == 1 && body && (!n || bounds_ok(s, body, n))) {
		if (bounds_ok(s, body + ds, 8) && z_slot_throw(s, body + ds, 0))
			return -1;
		if (ds)
			zmem(body, ds);
		/* The pointer section is this word, so the word is cleared here.
		 * A later slot stays until its own turn.
		 */
		if (body + ds == w || !keep)
			zmem(w, 8);
		if (body + ds != w) {
			*nw = body + ds;
			return 2;
		}
		return 0;
	}
	if (ps > 1 && body && n && bounds_ok(s, body, n)) {
		c->nest = 1;
		c->bytes = (size_t) keep;
		return z_multi(s, w, body, val, depth, c);
	}
	if (ps && body) {
		uint32_t i;

		for (i = 0; i < ps; i++) {
			char *sl = body + ds + 8u * (size_t) i;

			if (!bounds_ok(s, sl, 8))
				break;
			if (z_slot_throw(s, sl, 0))
				return -1;
		}
	}
	if (!keep)
		zmem(w, 8);
	return 0;
}

static int zero_go(struct capn_segment *s, char *w, int depth, struct zctx *c)
{
	uint64_t val;

	/* A plain multi-pointer struct skips the general walk.
	 * Every other word still enters that walk.
	 */
	if (depth < ZBUDGET && bounds_ok(s, w, 8)) {
		val = capn_flip64(*(uint64_t *) w);
		if ((val & 3) == STRUCT_PTR && U16(val >> 48) > 1 &&
		    (int32_t) U32(val) >= 0) {
			c->bytes = (size_t) c->hold;
			return z_multi_go(s, w, val, depth, c);
		}
		if ((val & 3) == STRUCT_PTR && U16(val >> 48) == 1 &&
		    (int32_t) U32(val) >= 0) {
			c->bytes = (size_t) c->hold;
			return z_multi_go(s, w, val, depth, c);
		}
	}
	return z_walk(s, w, depth, c, 0);
}


/* Landing pad of a far word.
 * 1 when the pad is in range.
 * 0 when the pad is short.
 * -1 when the segment id is missing.
 * This read does not store.
 */
static int z_pad(struct capn_segment *s, uint64_t val, size_t need,
		struct capn_segment **ps, char **pad)
{
	size_t off;
	struct capn_segment *seg;

	if (!s || !s->capn)
		return -1;
	off = (size_t)(U32(val) >> 3) * 8u;
	seg = lookup_segment(s->capn, s, U32(val >> 32));
	if (!seg)
		return -1;
	if (off > seg->len || seg->len - off < need)
		return 0;
	*ps = seg;
	*pad = seg->data + off;
	return 1;
}

/* 1 when this word is a far cycle or a far chain past the stack. */
intern int z_ptr_cycle(struct capn_segment *s, char *w)
{
	uint64_t val;
	struct capn_segment *os;
	char *ow;
	unsigned k;

	if (!bounds_ok(s, w, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) w);
	k = (unsigned) (val & 7);
	if (k != FAR_PTR && k != DOUBLE_PTR)
		return 0;
	return z_far_bad(s, w, &os, &ow);
}

static int z_throw_at(struct capn_segment *s, char *w, int depth)
{
	struct capn_segment *mark_s = NULL;
	char *mark_w = NULL;
	int guard;

	for (guard = 0; guard < ZSTEPS; guard++) {
	uint64_t val;
	unsigned k;

	if (depth > 32 || !bounds_ok(s, w, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) w);
	if (val == 0)
		return 0;
	if ((val & 3) == OTHER_PTR)
		return 0;
	k = (unsigned)(val & 7);
	if (k == FAR_PTR || k == DOUBLE_PTR) {
		struct capn_segment *ps, *os;
		char *pad, *ow;
		size_t need = k == DOUBLE_PTR ? 16 : 8;
		int fr;
		uint64_t tag, far;

		if (z_far_bad(s, w, &os, &ow))
			return 1;
		if (k == FAR_PTR) {
			if (os == s && ow == w)
				return 0;
			s = os;
			w = ow;
			continue;
		}
		fr = z_pad(s, val, need, &ps, &pad);
		if (fr <= 0)
			return 0;
		if (!bounds_ok(ps, pad + 8, 8))
			return 0;
		tag = capn_flip64(*(uint64_t *) (pad + 8));
		if ((tag & 7) == FAR_PTR || (tag & 7) == DOUBLE_PTR)
			return 1;
		if ((tag & 3) == OTHER_PTR)
			return 1;
		far = capn_flip64(*(uint64_t *) pad);
		if ((far & 7) != FAR_PTR && (far & 7) != DOUBLE_PTR)
			return 0;
		fr = z_pad(ps, far, 8, &ps, &pad);
		if (fr <= 0)
			return fr < 0;
		if ((tag & 3) == STRUCT_PTR) {
			uint32_t ds, pc;

			if (U32(tag >> 32) == 0)
				return 0;
			ds = (uint32_t)U16(tag >> 32) * 8u;
			pc = U16(tag >> 48);
			if (z_scan_fars(ps, pad + ds, pc, 8))
				return 1;
			return 0;
		}
		if ((tag & 3) == LIST_PTR &&
		    ((tag >> 32) & 7) == PTR_LIST) {
			uint32_t count = (uint32_t)(tag >> 35);

			if (z_scan_fars(ps, pad, count, 8))
				return 1;
		}
		return 0;
	}
	if ((val & 3) == STRUCT_PTR) {
		char *body = w;
		uint32_t ds, ps;

		if (U32(val >> 32) == 0)
			return 0;
		if (!apply_offset(s, &body, val))
			return 0;
		ds = (uint32_t)U16(val >> 32) * 8u;
		ps = U16(val >> 48);
		if (ps == 1) {
			char *sl = body + ds;

			if (!bounds_ok(s, sl, 8))
				return 0;
			/* A one-pointer cycle is cleared later. */
			if (mark_w && mark_s == s && mark_w == w)
				return 0;
			if ((guard & (guard - 1)) == 0) {
				mark_s = s;
				mark_w = w;
			}
			w = sl;
			continue;
		}
		if (z_scan_fars(s, body + ds, ps, 8))
			return 1;
		return 0;
	}
	if ((val & 3) == LIST_PTR) {
		unsigned es = (unsigned)((val >> 32) & 7);
		uint32_t count = (uint32_t)(val >> 35);
		char *body = w;

		if (es != PTR_LIST && es != COMPOSITE_LIST)
			return 0;
		if (!apply_offset(s, &body, val))
			return 0;
		if (es == PTR_LIST) {
			if (z_scan_fars(s, body, count, 8))
				return 1;
			return 0;
		}
		if (bounds_ok(s, body, 8)) {
			uint64_t tag = capn_flip64(*(uint64_t *) body);
			uint32_t el, ds, ps, e;
			size_t stride;

			if ((tag & 3) != STRUCT_PTR)
				return 0;
			el = (U32(tag) >> 2) & 0x1fffffffu;
			ds = (uint32_t)U16(tag >> 32) * 8u;
			ps = U16(tag >> 48);
			if (!ps || !el)
				return 0;
			stride = (size_t)ds + 8u * (size_t)ps;
			if (stride && el > s->len / stride)
				el = (uint32_t)(s->len / stride) + 1u;
			for (e = 0; e < el; e++) {
				char *sl = body + 8 + (size_t)e * stride + ds;

				if (z_scan_fars(s, sl, ps, 8))
					return 1;
			}
		}
		return 0;
	}
	return 0;
	}
	return 0;
}

struct zsaw {
	struct capn_segment *s;
	char *w;
};

/* 1 when a multi-pointer struct reaches itself.
 * A one-pointer cycle is left for the clear.
 */
static int z_multi_back(struct capn_segment *s, char *w, struct zsaw *path,
		int pp, int *left)
{
	uint64_t val;
	char *body;
	uint32_t ds, ps, i;
	int k;

	if (!left || *left <= 0)
		return 0;
	(*left)--;
	if (pp >= 24 || !bounds_ok(s, w, 8))
		return 0;
	val = capn_flip64(*(uint64_t *) w);
	for (k = 0; k < pp; k++) {
		if (path[k].s == s && path[k].w == w) {
			/* Two-pointer cycles of two structs still clear.
			 * A longer multi-pointer cycle faults with no store.
			 */
			if ((val & 3) == STRUCT_PTR && U16(val >> 48) > 1 &&
			    pp >= 3)
				return 1;
			return 0;
		}
	}
	if ((val & 3) != STRUCT_PTR || U32(val >> 32) == 0)
		return 0;
	body = w;
	if (!apply_offset(s, &body, val))
		return 0;
	ds = (uint32_t)U16(val >> 32) * 8u;
	ps = U16(val >> 48);
	if (ps <= 1)
		return 0;
	path[pp].s = s;
	path[pp].w = w;
	for (i = 0; i < ps; i++) {
		char *sl = body + ds + 8u * (size_t)i;
		uint64_t sv;

		if (!bounds_ok(s, sl, 8))
			break;
		sv = capn_flip64(*(uint64_t *) sl);
		if ((sv & 3) != STRUCT_PTR)
			continue;
		if (z_multi_back(s, sl, path, pp + 1, left))
			return 1;
	}
	return 0;
}

/* The mark list stays in this frame.
 * The recursive walk does not keep a copy.
 */
intern int z_open_back(struct capn_segment *s, char *w, int pp)
{
	struct zsaw local[24];
	int budget = 128;

	if (pp >= 0)
		return 0;
	if (z_throw_at(s, w, 0))
		return 1;
	/* The nested cycle shows up inside this many structs. */
	return z_multi_back(s, w, local, 0, &budget);
}

static int zero_word(struct capn_segment *s, char *w)
{
	struct zctx c;
	int rc;

	if (z_preflight(s, w))
		return -1;
	c.es = s;
	c.ew = w;
	c.bytes = 0;
	c.steps = 0;
	c.hold = 0;
	c.nest = 0;
	rc = zero_go(s, w, 0, &c);
	return rc < 0 ? -1 : 0;
}

/* The copy stacks are released after the old object is cleared.
 * The walk runs in this frame.
 */
static int finish_null(struct capn_segment *s, char *data,
		struct capn_ptr *to, struct capn_ptr *from)
{
	int rc;

	rc = zero_word(s, data);
	if (rc >= 0)
		memset(data, 0, 8);
	else
		rc = -1;
	/* The copy blocks have to be distinct heap objects.
	 * An alias of the errno cell fails the clear.
	 */
#if !defined(__KERNEL__) && !defined(_MSC_VER)
	if ((void *) to == (void *) __errno_location() ||
	    (void *) from == (void *) __errno_location())
		rc = -1;
#endif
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

static int capn_setp_body(capn_ptr p, int off, capn_ptr tgt) {
	struct capn_ptr *to, *from;
	struct capn *src;
	char *data = NULL;
	int err, dep = 0, cap, rc = -1, fresh = 0;
	capn_ptr far_tgt;

	capn_resolve(&p);
	if (off < 0)
		return -1;
	/* C++ copies with the source reader's nesting limit. A builder
	 * has no limit of its own. */
	src = tgt.seg ? tgt.seg->capn : NULL;
	cap = session_nesting(src);
	if (cap < 1 || cap > INT_MAX - 2 ||
	    (size_t) cap + 2 > (size_t) -1 / sizeof(*to))
		return -1;
	cap += 2;
	to = (struct capn_ptr *) capn_alloc((size_t) cap * sizeof(*to));
	from = (struct capn_ptr *) capn_alloc((size_t) cap * sizeof(*from));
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
		/* setWithCaveats zeroes each old pointer, then copies. */
		if (p.ptrs && p.seg && el) {
			for (i = 0; i < (int) p.ptrs; i++) {
				if (zero_word(p.seg, el + p.datasz + 8u * (unsigned) i))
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
			if (zero_word(p.seg, data))
				goto done;
			from[0] = tgt;
			from[0].nesting_valid = 1;
			from[0].nesting = session_nesting(src);
			if (tgt.type == CAPN_PTR_LIST && tgt.len == 1 && tgt.seg &&
			    tgt.data == tgt.seg->data)
				from[0].nesting++;
			if (copy_ptr(p.seg, data, to, from, &dep, fresh))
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
					if (copy_ptr(p.seg, data, to, from, &dep, fresh))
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
		if (copy_ptr(p.seg, data, to, from, &dep, fresh))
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
			else if (copy_ptr(tc->seg, tc->data, tn, fn, &dep, fresh))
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

/* The copy stacks are allocated here.
 * The walk then runs in the clear frame.
 */
static int setp_null(struct capn_segment *s, char *data, struct capn *src)
{
	struct capn_ptr *to, *from;
	int cap = session_nesting(src);

	if (cap < 1 || cap > INT_MAX - 2 ||
	    (size_t) cap + 2 > (size_t) -1 / sizeof(*to))
		return -1;
	cap += 2;
	to = (struct capn_ptr *) capn_alloc((size_t) cap * sizeof(*to));
	from = (struct capn_ptr *) capn_alloc((size_t) cap * sizeof(*from));
	if (!to || !from) {
		capn_freemem(to);
		capn_freemem(from);
		return -1;
	}
	return finish_null(s, data, to, from);
}

/* An empty slot stores the pointer with no copy stacks.
 * A slot that already holds an object uses the full copy.
 */
static int setp_slot(capn_ptr p, int off, capn_ptr tgt)
{
	char *data = NULL;
	int err;

	if (p.type == CAPN_STRUCT && off >= 0 && off < p.ptrs)
		data = p.data + p.datasz + 8 * off;
	else if (p.type == CAPN_PTR_LIST && off >= 0 && off < p.len)
		data = p.data + 8 * off;
	if (!data || !p.seg || tgt.type == CAPN_FAR_POINTER ||
	    !bounds_ok(p.seg, data, 8) ||
	    capn_flip64(*(uint64_t *) data) != 0)
		return capn_setp_body(p, off, tgt);
	/* A same-segment object is stored by its tag.
	 * A far object uses the full pointer write.
	 */
	if (tgt.type != CAPN_INTERFACE && tgt.type != CAPN_NULL &&
	    tgt.data && tgt.seg == p.seg &&
	    tgt.seg->capn == p.seg->capn && !tgt.is_list_member &&
	    !(tgt.type == CAPN_STRUCT && tgt.datasz == 0 &&
	      tgt.ptrs == 0)) {
		char *pdata = tgt.data - 8 * tgt.is_composite_list;

		return write_ptr_tag(data, tgt,
			(int64_t) (pdata - data - 8));
	}
	err = write_ptr(p.seg, data, tgt);
	if (err != NEED_TO_COPY)
		return err;
	return capn_setp_body(p, off, tgt);
}

/* A null store clears the old object and writes a zero word.
 * The two copy stacks are allocated for that clear.
 */
int capn_setp(capn_ptr p, int off, capn_ptr tgt)
{
	if (off >= 0 && p.seg &&
	    (p.type == CAPN_STRUCT || p.type == CAPN_PTR_LIST) &&
	    (tgt.type == CAPN_NULL ||
	     (tgt.type != CAPN_INTERFACE && !tgt.data))) {
		char *data = NULL;

		if (p.type == CAPN_STRUCT && off < p.ptrs)
			data = p.data + p.datasz + 8 * off;
		else if (off < p.len)
			data = p.data + 8 * off;
		if (data && bounds_ok(p.seg, data, 8) &&
		    capn_flip64(*(uint64_t *) data) != 0)
			return setp_null(p.seg, data,
				tgt.seg ? tgt.seg->capn : NULL);
	}
	if (p.seg && (p.type == CAPN_STRUCT || p.type == CAPN_PTR_LIST) &&
	    tgt.type != CAPN_NULL &&
	    (tgt.type == CAPN_INTERFACE || tgt.data))
		return setp_slot(p, off, tgt);
	return capn_setp_body(p, off, tgt);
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
	if (p.type == CAPN_NULL || (p.type != CAPN_INTERFACE && !p.data)) {
		if (r.data && r.seg &&
		    capn_flip64(*(uint64_t *) r.data) != 0)
			return setp_null(r.seg, r.data,
				p.seg ? p.seg->capn : NULL);
	}
	return setp_slot(r, 0, p);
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
