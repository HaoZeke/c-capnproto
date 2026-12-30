#define _POSIX_C_SOURCE 200809L
#include "capn-dyn.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The typed list word from NullElementPastTheSegmentMatchesDevelop.
 * Compile against one library and run that library:
 *   clang -O2 -std=c99 -Wall -D_FILE_OFFSET_BITS=64 -I lib -I compiler \
 *     -o json-typed-word scripts/json-typed-word.c -L <lib-dir> -lcapnp_c -ldl
 *   LD_LIBRARY_PATH=<lib-dir> ./json-typed-word
 * A null element type and a UInt32 element share the word
 * 1 | (100 << 2) | (7 << 32) | (1 << 35).
 */

static void zf(struct capn_dyn_field *f, const char *name, uint8_t kind)
{
	memset(f, 0, sizeof *f);
	f->name = name;
	f->type.kind = kind;
	f->discriminant = CAPN_DYN_NO_DISCRIMINANT;
}

static void zs(struct capn_dyn_struct *s, const char *name, uint16_t words,
               uint16_t ptrs, struct capn_dyn_field *fields, int nfields)
{
	memset(s, 0, sizeof *s);
	s->name = name;
	s->data_words = words;
	s->pointers = ptrs;
	s->fields = fields;
	s->nfields = nfields;
}

static void put_le64(char *p, uint64_t v)
{
	int i;

	for (i = 0; i < 8; i++)
		p[i] = (char) ((v >> (8 * i)) & 0xff);
}

static void show(const char *tag, char *out, struct capn *c)
{
	if (out == NULL)
		printf("%s NONE err %d\n", tag, c->decode_err);
	else {
		printf("%s [%s] err %d\n", tag, out, c->decode_err);
		free(out);
	}
}

int main(void)
{
	struct capn_dyn_field f;
	struct capn_dyn_struct box;
	struct capn_dyn_type u32;
	struct capn c;
	capn_ptr root;
	const uint64_t word = 1ull | (100ull << 2) | (7ull << 32) | (1ull << 35);
	int flags;

	zf(&f, "xs", CAPN_DYN_LIST);
	zs(&box, "Box", 0, 1, &f, 1);
	capn_init_malloc(&c);
	root = capn_new_struct(capn_root(&c).seg, 0, 1);
	put_le64(root.data, word);
	for (flags = 0; flags < 2; flags++) {
		char tag[64];

		snprintf(tag, sizeof tag, "null-elem flags %d", flags);
		c.decode_err = 0;
		show(tag, capn_dyn_to_json(&box, root,
		                           flags == 0 ? CAPN_DYN_COMPACT : 0), &c);
	}
	memset(&u32, 0, sizeof u32);
	u32.kind = CAPN_DYN_UINT32;
	f.type.elem = &u32;
	for (flags = 0; flags < 2; flags++) {
		char tag[64];

		snprintf(tag, sizeof tag, "typed-elem flags %d", flags);
		c.decode_err = 0;
		show(tag, capn_dyn_to_json(&box, root,
		                           flags == 0 ? CAPN_DYN_COMPACT : 0), &c);
	}
	capn_free(&c);
	return 0;
}
