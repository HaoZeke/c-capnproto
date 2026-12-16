/* One-pointer step of the clear.
 * capn.c includes this file so the helpers stay in that unit.
 */
#ifndef CAPN_ZONE_INCLUDED
#define CAPN_ZONE_INCLUDED

#include "capnp_c.h"
#include "capn-z.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef STRUCT_PTR
#define STRUCT_PTR 0
#endif
#ifndef LIST_PTR
#define LIST_PTR 1
#endif
#ifndef FAR_PTR
#define FAR_PTR 2
#endif
#ifndef OTHER_PTR
#define OTHER_PTR 3
#endif
#ifndef DOUBLE_PTR
#define DOUBLE_PTR 6
#endif

#ifndef U32
#define U32(val) ((uint32_t) (val))
#endif
#ifndef U16
#define U16(val) ((uint16_t) (val))
#endif

static int zero_go(struct capn_segment *s, char *w, int depth, struct zctx *c);
static size_t z_list_n(uint64_t val);

#ifndef ZBUDGET
#define ZBUDGET 8
#endif
#ifndef ZSTEPS
#define ZSTEPS 80000000
#endif

/* 1 when a data word may point at this segment.
 * 0 for an empty word and for an offset past either end of the segment,
 * which is the filler pattern.
 */
static int z_plain(struct capn_segment *s, char *data, uint32_t ds)
{
	char *p;
	char *end;
	int32_t lim;

	if (!s || !s->data || !data || !ds)
		return 0;
	lim = (int32_t) (s->len / 8u);
	if (lim < 1)
		return 0;
	end = data + ds;
	for (p = data; p + 8 <= end; p += 8) {
		uint64_t v = capn_flip64(*(uint64_t *) p);
		int32_t off;

		if (v == 0)
			continue;
		if ((v & 7) == FAR_PTR || (v & 7) == DOUBLE_PTR)
			return 1;
		if ((v & 3) != STRUCT_PTR && (v & 3) != LIST_PTR)
			continue;
		off = (int32_t) ((int32_t) U32(v) >> 2);
		if (off >= -lim && off <= lim)
			return 1;
	}
	return 0;
}

static int z_one(struct capn_segment *s, char *w, char *body, uint32_t datasz,
		int keep, int depth, struct zctx *c);

/* One-pointer spine.
 * The first word stays when the caller set hold.
 * The parent body clears that word.
 * A different shape is cleared by zero_go.
 */
static int z_arm(struct capn_segment *s, char *w, int depth, struct zctx *c)
{
	char *origin = w;
	int hop = 0;
	int keep;
	int fresh = 1;

	if (depth >= ZBUDGET && !c->nest)
		return zero_go(s, w, depth, c);
	keep = c->hold;
	c->hold = 0;
	for (;;) {
		uint64_t val, sv;
		char *body, *slot;
		uint32_t ds, ps;
		size_t n;
		int counted = 0;

		if (!bounds_ok(s, w, 8))
			return 0;
		if (++c->steps > ZSTEPS)
			return -1;
		counted = 1;
		val = capn_flip64(*(uint64_t *) w);
		if (val == 0)
			return 0;
		if (hop && w == origin)
			return 0;
		hop = 1;
		if ((unsigned) (val & 7) == FAR_PTR ||
		    (unsigned) (val & 7) == DOUBLE_PTR ||
		    (val & 3) == OTHER_PTR || (val & 3) != STRUCT_PTR)
			goto slow;
		if (U32(val >> 32) == 0) {
			if (!keep)
				zmem(w, 8);
			return 0;
		}
		body = w;
		if (!apply_offset(s, &body, val))
			goto slow;
		ds = (uint32_t) U16(val >> 32) * 8u;
		ps = U16(val >> 48);
		if ((size_t) ds > (size_t) -1 - 8u * (size_t) ps)
			goto slow;
		n = (size_t) ds + 8u * (size_t) ps;
		if (n && (uintptr_t) (void *) w >= (uintptr_t) (void *) body &&
		    (uintptr_t) (void *) w - (uintptr_t) (void *) body < n)
			goto slow;
		if (ps == 0) {
			if (ds == 8 && bounds_ok(s, body, 8)) {
				uint64_t dv = capn_flip64(*(uint64_t *) body);
				int32_t off = (int32_t) ((int32_t) U32(dv) >> 2);

				if (((dv & 3) == STRUCT_PTR || (dv & 3) == LIST_PTR) &&
				    off < 0 && off >= -16)
					goto slow;
			}
			if (ds && !bounds_ok(s, body, ds))
				goto slow;
			if (ds)
				zmem(body, ds);
			if (!keep)
				zmem(w, 8);
			return 0;
		}
		if (ps != 1 || (n && !bounds_ok(s, body, n)))
			goto slow;
		slot = body + ds;
		if (!bounds_ok(s, slot, 8))
			goto slow;
		sv = capn_flip64(*(uint64_t *) slot);
		if (!((sv == 0 ||
		       ((sv & 3) == STRUCT_PTR &&
			(int32_t) ((int32_t) U32(sv) >> 2) >= 0 &&
			slot >= w)) &&
		      (ds == 0 || !z_plain(s, body, ds))))
			goto slow;
		if (ds)
			zmem(body, ds);
		if (!keep)
			zmem(w, 8);
		keep = 0;
		fresh = 0;
		w = slot;
		continue;
slow:
		if (counted)
			c->steps--;
		if (fresh)
			c->hold = keep;
		return z_walk(s, w, depth, c, 0);
	}
}

/* 2 when this frame already cleared the struct.
 * Other values come from the slow step.
 */
static int z_forward(struct capn_segment *s, char *w, char *body, uint32_t datasz,
		int keep, int depth, struct zctx *c)
{
	char *slot = body + datasz;
	uint64_t val;

	if (bounds_ok(s, slot, 8)) {
		val = capn_flip64(*(uint64_t *) slot);
		if ((val == 0 ||
		     ((val & 3) == STRUCT_PTR &&
		      (int32_t) ((int32_t) U32(val) >> 2) >= 0 &&
		      slot >= w)) &&
		    (datasz == 0 || !z_plain(s, body, datasz))) {
			if (datasz)
				zmem(body, datasz);
			if (!keep)
				zmem(w, 8);
			c->ew = slot;
			return 2;
		}
	}
	return z_one(s, w, body, datasz, keep, depth, c);
}

static int z_data_live(struct capn_segment *s, char *data, uint32_t ds)
{
	char *p, *end;
	int32_t lim;

	if (!s || !s->data || !data || !ds)
		return 0;
	lim = (int32_t) (s->len / 8u);
	if (lim < 1)
		return 0;
	end = data + ds;
	for (p = data; p + 8 <= end; p += 8) {
		uint64_t v;
		int32_t off;
		unsigned k;
		char *t;

		if (!bounds_ok(s, p, 8))
			return 0;
		v = capn_flip64(*(uint64_t *) p);
		if (v == 0)
			continue;
		k = (unsigned) (v & 7);
		if (k == FAR_PTR || k == DOUBLE_PTR) {
			size_t o;

			if (U32(v >> 32) != (uint32_t) s->id)
				continue;
			o = (size_t) (U32(v) >> 3) * 8u;
			if (o < s->len)
				return 1;
			continue;
		}
		if ((v & 3) != STRUCT_PTR && (v & 3) != LIST_PTR)
			continue;
		off = (int32_t) ((int32_t) U32(v) >> 2);
		if (off < -lim || off > lim)
			continue;
		t = p + 8;
		if (off >= 0) {
			if ((size_t) off > (size_t) -1 / 8u)
				continue;
			t = p + 8 + (size_t) off * 8u;
		} else {
			size_t back = (size_t) (-(int64_t) off) * 8u;

			if ((uintptr_t) (void *) (p + 8) <
			    (uintptr_t) (void *) s->data + back)
				continue;
			t = p + 8 - back;
		}
		if (t >= s->data && t < s->data + s->len)
			return 1;
	}
	return 0;
}

/* 1 or 2 when the child points back at this struct.
 * 0 otherwise.
 */
static int z_back(struct capn_segment *s, char *w, char *body, char *slot,
		uint64_t sv, uint32_t datasz)
{
	char *tb = slot;
	size_t tn;
	uintptr_t a, b;

	if (!apply_offset(s, &tb, sv))
		return 0;
	if ((sv & 3) == STRUCT_PTR) {
		tn = (size_t) U16(sv >> 32) * 8u + 8u * (size_t) U16(sv >> 48);
	} else {
		tn = z_list_n(sv);
	}
	if (!tn)
		tn = 8;
	a = (uintptr_t) (void *) tb;
	b = a + tn;
	if ((sv & 3) == STRUCT_PTR &&
	    (uintptr_t) (void *) w >= a && (uintptr_t) (void *) w < b) {
		if (U16(sv >> 48) > 1)
			return 2;
		if (U16(sv >> 48) == 0)
			return 1;
		return 0;
	}
	if (datasz && !((uintptr_t) (void *) w >= a &&
			(uintptr_t) (void *) w < b)) {
		uintptr_t d0 = (uintptr_t) (void *) body;
		uintptr_t d1 = d0 + datasz;

		if (a < d1 && d0 < b)
			return 1;
	}
	return 0;
}

/* 2 when c->ew is the next pointer word.
 * 0 when this struct is finished.
 * -1 when the walk failed.
 */
static int z_one(struct capn_segment *s, char *w, char *body, uint32_t datasz,
		int keep, int depth, struct zctx *c)
{
	char *slot = body + datasz;
	uint64_t sv = 0;
	int back = 0;
	int rc;

	/* The pointer section is this word.
	 * The walk that ignores overlap clears the word and stops.
	 */
	if (slot == w) {
		if (datasz)
			zmem(body, datasz);
		zmem(w, 8);
		return 0;
	}
	if (bounds_ok(s, slot, 8))
		sv = capn_flip64(*(uint64_t *) slot);
	if (sv) {
		unsigned sk = (unsigned) (sv & 7);

		if (sk == FAR_PTR || sk == DOUBLE_PTR ||
		    (sv & 3) == OTHER_PTR || (sv & 3) == LIST_PTR)
			back = 1;
		else if (((int32_t) U32(sv) < 0 || slot < w) &&
		    ((sv & 3) == STRUCT_PTR || (sv & 3) == LIST_PTR))
			back = z_back(s, w, body, slot, sv, datasz);
	}
	if (back == 0 && z_data_live(s, body, datasz))
		back = 1;
	if (back == 2) {
		if (datasz)
			zmem(body, datasz);
		if (!keep)
			zmem(w, 8);
		c->ew = slot;
		return 2;
	}
	if (back == 1) {
		c->hold = 1;
		rc = zero_go(s, slot, depth + 1, c);
		c->hold = 0;
		if (rc < 0)
			return -1;
		if (capn_flip64(*(uint64_t *) w) == 0)
			return 0;
		if (datasz)
			zmem(body, datasz);
		zmem(slot, 8);
		if (!keep)
			zmem(w, 8);
		return 0;
	}
	if (datasz)
		zmem(body, datasz);
	if (!keep)
		zmem(w, 8);
	c->ew = slot;
	return 2;
}

#endif
