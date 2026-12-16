/* Shared by the clear in capn.c and the one-pointer step in capn-zone.c. */
#ifndef CAPN_Z_H
#define CAPN_Z_H
struct zctx {
	struct capn_segment *es;
	char *ew;
	size_t bytes;
	int steps;
	int hold;
	int nest;
};
#endif
