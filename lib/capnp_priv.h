/* vim: set sw=8 ts=8 sts=8 noet: */
/* capnp_c.h
 *
 * Copyright (C) 2013 James McKaskill
 * Copyright (C) 2014 Steve Dee
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

/*
 * functions / structures in this header are private to the capnproto-c
 * library;  applications should not call or use them.
 */

#ifndef CAPNP_PRIV_H
#define CAPNP_PRIV_H

#include "capnp_c.h"

#if defined(__GNUC__) && __GNUC__ >= 4
# define intern __attribute__((visibility ("internal")))
#else
# define intern /**/
#endif

/* capn_stream encapsulates the needed fields for capn_(deflate|inflate) in a
 * similar manner to z_stream from zlib
 *
 * The user should set next_in, avail_in, next_out, avail_out to the
 * available in/out buffers before calling capn_(deflate|inflate).
 *
 * Other fields should be zero initialized.
 */
struct capn_stream {
	const uint8_t *next_in;
	size_t avail_in;
	uint8_t *next_out;
	size_t avail_out;
	unsigned zeros, raw;

	uint8_t inflate_buf[8];
	size_t avail_buf;
};

#define CAPN_MISALIGNED -1
#define CAPN_NEED_MORE -2

/* capn_deflate deflates a stream to the packed format
 * capn_inflate inflates a stream from the packed format
 *
 * Returns:
 * CAPN_MISALIGNED - if the unpacked data is not 8 byte aligned
 * CAPN_NEED_MORE - inflate needs more packed input to fill remaining
 * output; deflate needs more output room
 * 0 - success: inflate filled the output buffer; deflate consumed all input
 */
intern int capn_deflate(struct capn_stream*);
intern int capn_inflate(struct capn_stream*);

/* The heap allocator accepts an object the int-sized create callback
 * cannot name. capn_using_malloc is true for a session from
 * capn_init_malloc. */
intern int capn_using_malloc(const struct capn *c);
intern struct capn_segment *capn_malloc_segment(size_t sz);

/* The far-run scan lives in its own unit so the clear keeps one copy. */
intern int bounds_ok(struct capn_segment *s, const char *p, size_t bytes);
intern int z_ptr_cycle(struct capn_segment *s, char *w);
intern int z_scan_fars(struct capn_segment *s, char *p, uint32_t n,
		size_t stride);
intern int z_open_back(struct capn_segment *s, char *w, int pp);
intern int z_preflight(struct capn_segment *s, char *w);

#endif /* CAPNP_PRIV_H */
