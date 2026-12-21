/* List(UInt64) copy on this library and on develop.
 * Counts are 268435456 and 268435455.
 * The command is recorded in logs/big-u64.txt.
 */
#include "capnp_c.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void one(const char *side, uint32_t count, uint32_t expect_len)
{
	struct capn src, dst;
	struct capn_segment *ss, *d1;
	capn_list64 lst;
	int rc;

	capn_init_malloc(&src);
	capn_init_malloc(&dst);
	ss = capn_root(&src).seg;
	lst = capn_new_list64(ss, (int)count);
	if (!lst.p.data) {
		printf("count %u %s alloc failed\n", count, side);
		capn_free(&src);
		capn_free(&dst);
		return;
	}
	if (capn_set64(lst, 0, 0x5a))
		printf("count %u %s set64 failed\n", count, side);
	rc = capn_setp(capn_root(&dst), 0, lst.p);
	d1 = dst.seglist ? dst.seglist->next : NULL;
	printf("count %u %s rc %d seg1 %u byte8 %02x\n", count, side, rc,
		d1 ? (unsigned)d1->len : 0u,
		d1 && d1->data ? (unsigned)(unsigned char)d1->data[8] : 0u);
	if (!d1 || d1->len != expect_len)
		printf("count %u %s length mismatch\n", count, side);
	capn_free(&src);
	capn_free(&dst);
}

int main(void)
{
	one("lib", 268435456u, 2147483656u);
	one("lib", 268435455u, 2147483648u);
	return 0;
}
