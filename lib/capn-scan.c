/* vim: set sw=8 ts=8 sts=8 noet: */
/* The far-run scan is separate so the clear keeps a single copy. */

#include "capnp_priv.h"

/* 1 when a word in this run is a far cycle or a long far chain. */
intern int z_scan_fars(struct capn_segment *s, char *p, uint32_t n,
		size_t stride)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		char *sl = p + (size_t) i * stride;

		if (!bounds_ok(s, sl, 8))
			return 0;
		if (z_ptr_cycle(s, sl))
			return 1;
	}
	return 0;
}

/* 1 when the clear must return before the first store. */
intern int z_preflight(struct capn_segment *s, char *w)
{
	int pp;

	if (!s || !bounds_ok(s, w, 8))
		return 0;
	/* Word addresses are even.
	 * The mark list is allocated in the callee.
	 */
	pp = -1 + (int) ((uintptr_t) (void *) w & 1u);
	if (z_open_back(s, w, pp))
		return 1;
	return 0;
}
