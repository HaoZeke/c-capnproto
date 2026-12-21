/* Layouts whose body covers the pointer word.
 * The expected bytes come from Cap'n Proto 1.4.0.
 */
#ifndef OVERLAP_LAYOUTS_H
#define OVERLAP_LAYOUTS_H

#include <stdint.h>
#include <string.h>

static uint64_t ov_tag_sp(int off, int dw, int ps)
{
	return (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) dw << 32) | ((uint64_t) ps << 48);
}

static uint64_t ov_tag_lp(int off, int es, int count)
{
	return 1ull | (uint64_t) ((uint32_t) off << 2) |
		((uint64_t) es << 32) | ((uint64_t) count << 35);
}

static void ov_cover_emit(uint64_t head, int slot,
		void (*emit)(const uint64_t *w, void *ud), void *ud)
{
	int dw, ps, off;

	for (dw = 0; dw <= 8; dw++) {
		for (ps = 0; ps <= 8; ps++) {
			int n = dw + ps;
			int off_max, off_min;
			uint64_t w[8];

			if (n < 1 || n > 8)
				continue;
			off_max = -(slot + 1);
			off_min = -(slot + n);
			if (off_min < -8)
				off_min = -8;
			if (off_min > off_max)
				continue;
			for (off = off_min; off <= off_max; off++) {
				memset(w, 0, sizeof w);
				w[0] = head;
				w[slot] = ov_tag_sp(off, dw, ps);
				emit(w, ud);
			}
		}
	}
}

static void ov_each_layout(void (*emit)(const uint64_t *w, void *ud), void *ud)
{
	int dw, ps, off, rep, count, loff, pdw, pps, slot;
	uint64_t w[8];

	for (dw = 0; dw <= 8; dw++) {
		for (ps = 0; ps <= 8; ps++) {
			int n = dw + ps;

			if (n < 1 || n > 8)
				continue;
			for (off = -16; off <= 0; off++) {
				int start = 1 + off;
				int end = start + n;

				if (start <= 0 && end > 0 && end <= 8 &&
				    start >= -8) {
					memset(w, 0, sizeof w);
					w[0] = ov_tag_sp(off, dw, ps);
					emit(w, ud);
				}
			}
		}
	}
	for (count = 1; count <= 8; count++) {
		for (off = -16; off <= 0; off++) {
			int start = 1 + off;
			int end = start + count;

			if (start <= 0 && end > 0 && end <= 8 && start >= -8) {
				memset(w, 0, sizeof w);
				w[0] = ov_tag_lp(off, 6, count);
				emit(w, ud);
			}
		}
	}
	for (rep = 0; rep < 8; rep++) {
		for (dw = 0; dw <= 4; dw++) {
			for (ps = 0; ps <= 4; ps++) {
				if (!dw && !ps)
					continue;
				memset(w, 0, sizeof w);
				w[0] = ov_tag_sp(0, dw, ps);
				emit(w, ud);
			}
		}
	}
	for (pdw = 0; pdw <= 8; pdw++) {
		for (pps = 1; pps <= 8; pps++) {
			int last;

			if (pdw + pps > 8)
				continue;
			last = pdw + pps;
			if (last >= 8)
				continue;
			for (slot = 1 + pdw; slot <= last; slot++)
				ov_cover_emit(ov_tag_sp(0, pdw, pps), slot,
						emit, ud);
		}
	}
	for (count = 1; count <= 7; count++) {
		for (loff = 0; loff <= 4; loff++) {
			int start = 1 + loff;

			if (start + count > 8)
				continue;
			ov_cover_emit(ov_tag_lp(loff, 6, count), start,
					emit, ud);
		}
	}
	for (count = 1; count <= 7; count++) {
		for (loff = 0; loff <= 4; loff++) {
			int start = 1 + loff;

			if (start + count > 8)
				continue;
			ov_cover_emit(ov_tag_lp(loff, 7, count), start,
					emit, ud);
		}
	}
	/* Element 0 is a one-word struct. Its data word is element 1. */
	memset(w, 0, sizeof w);
	w[0] = ov_tag_lp(0, 6, 2);
	w[1] = ov_tag_sp(0, 1, 0);
	w[2] = 3;
	w[3] = 0x1111111111111111ull;
	emit(w, ud);

	/* A missing segment id at one hop of a far chain. */
	{
		int hops, at, i;

		for (hops = 1; hops <= 4; hops++) {
			if (hops + 1 > 7)
				continue;
			for (at = 0; at < hops; at++) {
				memset(w, 0, sizeof w);
				for (i = 0; i < hops; i++) {
					uint32_t id = i == at ? 0x5a5a5a5au : 0u;

					w[i] = 2ull | (uint64_t) ((i + 1) * 8) |
						((uint64_t) id << 32);
				}
				w[hops] = ov_tag_sp(0, 1, 0);
				emit(w, ud);
			}
		}
		for (hops = 1; hops <= 2; hops++) {
			int slots = hops * 2;

			for (at = 0; at < slots; at++) {
				int h;

				memset(w, 0, sizeof w);
				for (h = 0; h < hops; h++) {
					int base = h * 3;
					int far_at = h * 2;
					uint32_t id0 = far_at == at ? 0x5a5a5a5au : 0u;
					uint32_t id1 = far_at + 1 == at ? 0x5a5a5a5au : 0u;

					w[base] = 6ull | (uint64_t) ((base + 1) * 8) |
						((uint64_t) id0 << 32);
					w[base + 1] = 2ull | (uint64_t) ((base + 3) * 8) |
						((uint64_t) id1 << 32);
					w[base + 2] = h == hops - 1 ?
						ov_tag_sp(0, 0, 0) : ov_tag_sp(0, 0, 1);
				}
				emit(w, ud);
			}
		}
		memset(w, 0x5a, sizeof w);
		w[0] = 0x000000000000000eull;
		w[1] = 0x0000000000000022ull;
		w[2] = 0x0001000000000000ull;
		emit(w, ud);
	}
	memset(w, 0, sizeof w);
	w[0] = 0x0002000000000000ull;
	w[1] = 0x0001000000000004ull;
	w[2] = 0x0001000000000000ull;
	w[3] = 0x0001000000000004ull;
	w[5] = 0x0001000000000000ull;
	w[6] = 0x0000000100000000ull;
	w[7] = 0x1111111111111111ull;
	emit(w, ud);
	memset(w, 0, sizeof w);
	w[0] = 0x0002000000000000ull;
	w[1] = 0x0001000000000008ull;
	w[2] = 0x0001000000000008ull;
	w[4] = 0x0001000000000000ull;
	w[5] = 0x0001000000000000ull;
	emit(w, ud);
	memset(w, 0x5a, sizeof w);
	w[0] = 0x000000000000000eull;
	w[1] = 0x000000000000000aull;
	w[2] = 0x0000000100000000ull;
	emit(w, ud);
}

#endif
