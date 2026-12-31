/* capn-test.cpp
 *
 * Copyright (C) 2013 James McKaskill
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

#include <gtest/gtest.h>
/* The bundled gtest that autotools builds against predates GTEST_SKIP. */
#ifndef GTEST_SKIP
#define GTEST_SKIP() return GTEST_SUCCEED()
#endif
#include <cstddef>
#include <cstdint>
#include <cstring>

static int g_AddTag = 1;
#define ADD_TAG g_AddTag

#define CAPN_TEST_INCLUDE 1
#include "capn.c"
#include "capn-malloc.c"
/* The static archive stores the encoder inside capn.c.
 * This include supplies capn_dyn_to_json for the other test files. */
#define CAPN_DYN_INCLUDED 1
#include "capn-dyn.c"
#include "test.capnp.h"

template <int wordCount>
union AlignedData {
  uint8_t bytes[wordCount * 8];
  uint64_t words[wordCount];
};

class Session {
public:
  Session() {capn_init_malloc(&capn);}
  ~Session() {capn_free(&capn);}
  struct capn capn;
};





TEST(WireFormat, SimpleRawDataStruct) {
  AlignedData<2> data = {{
    // Struct ref, offset = 1, dataSize = 1, referenceCount = 0
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
    // Content for the data segment.
    0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef
  }};

  struct capn_segment seg;
  memset(&seg, 0, sizeof(seg));
  seg.data = (char*) data.bytes;
  seg.len = seg.cap = sizeof(data.bytes);

  struct capn ctx;
  memset(&ctx, 0, sizeof(ctx));
  capn_append_segment(&ctx, &seg);

  EXPECT_EQ(&seg, ctx.seglist);
  EXPECT_EQ(&seg, ctx.lastseg);
  EXPECT_EQ(&seg.hdr, ctx.segtree);
  EXPECT_EQ(1, ctx.segnum);
  EXPECT_EQ(0, seg.id);

  struct capn_ptr ptr = capn_getp(capn_root(&ctx), 0, 1);
  EXPECT_EQ(CAPN_STRUCT, ptr.type);
  EXPECT_EQ(8, ptr.datasz);
  EXPECT_EQ(0, ptr.ptrs);

  EXPECT_EQ(UINT64_C(0xefcdab8967452301), capn_read64(ptr, 0));
  EXPECT_EQ(UINT64_C(0), capn_read64(ptr, 8));
  EXPECT_EQ(UINT32_C(0x67452301), capn_read32(ptr, 0));
  EXPECT_EQ(UINT32_C(0xefcdab89), capn_read32(ptr, 4));
  EXPECT_EQ(UINT32_C(0), capn_read32(ptr, 8));
  EXPECT_EQ(UINT16_C(0x2301), capn_read16(ptr, 0));
  EXPECT_EQ(UINT16_C(0x6745), capn_read16(ptr, 2));
  EXPECT_EQ(UINT16_C(0xab89), capn_read16(ptr, 4));
  EXPECT_EQ(UINT16_C(0xefcd), capn_read16(ptr, 6));
  EXPECT_EQ(UINT16_C(0), capn_read16(ptr, 8));
}

static void setupStruct(struct capn *ctx) {
  struct capn_ptr root = capn_root(ctx);
  ASSERT_EQ(CAPN_PTR_LIST, root.type);
  ASSERT_EQ(1, root.len);

  struct capn_ptr ptr = capn_new_struct(root.seg, 16, 6);
  ASSERT_EQ(CAPN_STRUCT, ptr.type);
  EXPECT_EQ(16, ptr.datasz);
  EXPECT_EQ(6, ptr.ptrs);
  EXPECT_EQ(0, capn_setp(root, 0, ptr));

  EXPECT_EQ(0, capn_write64(ptr, 0, UINT64_C(0x1011121314151617)));
  EXPECT_EQ(0, capn_write32(ptr, 8, UINT32_C(0x20212223)));
  EXPECT_EQ(0, capn_write16(ptr, 12, UINT16_C(0x3031)));
  EXPECT_EQ(0, capn_write8(ptr, 14, 0x40));
  EXPECT_EQ(0, capn_write8(ptr, 15, (1 << 6) | (1 << 5) | (1 << 4) | (1 << 2)));

  capn_ptr subStruct = capn_new_struct(ptr.seg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, subStruct.type);
  EXPECT_EQ(8, subStruct.datasz);
  EXPECT_EQ(0, subStruct.ptrs);
  EXPECT_EQ(0, capn_write32(subStruct, 0, 123));
  EXPECT_NE(0, capn_write32(subStruct, 8, 124));
  EXPECT_EQ(0, capn_setp(ptr, 0, subStruct));

  capn_list32 list32 = capn_new_list32(ptr.seg, 3);
  capn_list64 list64 = {list32.p};
  ASSERT_EQ(CAPN_LIST, list32.p.type);
  EXPECT_EQ(3, list32.p.len);
  EXPECT_EQ(4, list32.p.datasz);
  EXPECT_EQ(0, capn_set32(list32, 0, 200));
  EXPECT_EQ(0, capn_set32(list32, 1, 201));
  EXPECT_EQ(0, capn_set32(list32, 2, 202));
  EXPECT_NE(0, capn_set32(list32, 3, 203));
  EXPECT_NE(0, capn_set64(list64, 0, 405));
  EXPECT_EQ(0, capn_setp(ptr, 1, list32.p));

  capn_ptr list = capn_new_list(ptr.seg, 4, 4, 1);
  ASSERT_EQ(CAPN_LIST, list.type);
  ASSERT_EQ(1, list.is_composite_list);
  EXPECT_EQ(4, list.len);
  EXPECT_EQ(8, list.datasz);
  EXPECT_EQ(1, list.ptrs);
  EXPECT_EQ(0, capn_setp(ptr, 2, list));
  for (int i = 0; i < 4; i++) {
    capn_ptr element = capn_getp(list, i, 1);
    ASSERT_EQ(CAPN_STRUCT, element.type);
    EXPECT_EQ(1, element.is_list_member);
    EXPECT_EQ(8, element.datasz);
    EXPECT_EQ(1, element.ptrs);
    EXPECT_EQ(0, capn_write32(element, 0, 300+i));

    capn_ptr subelement = capn_new_struct(element.seg, 8, 0);
    ASSERT_EQ(CAPN_STRUCT, subelement.type);
    EXPECT_EQ(8, subelement.datasz);
    EXPECT_EQ(0, subelement.ptrs);
    EXPECT_EQ(0, capn_write32(subelement, 0, 400+i));
    EXPECT_EQ(0, capn_setp(element, 0, subelement));
  }

  list = capn_new_ptr_list(ptr.seg, 5);
  ASSERT_EQ(CAPN_PTR_LIST, list.type);
  EXPECT_EQ(5, list.len);
  EXPECT_EQ(0, capn_setp(ptr, 3, list));
  for (int i = 0; i < 5; i++) {
    capn_list16 element = capn_new_list16(list.seg, i+1);
    ASSERT_EQ(CAPN_LIST, element.p.type);
    EXPECT_EQ(i+1, element.p.len);
    EXPECT_EQ(2, element.p.datasz);
    EXPECT_EQ(0, element.p.ptrs);
    EXPECT_EQ(0, capn_setp(list, i, element.p));
    for (int j = 0; j <= i; j++) {
      EXPECT_EQ(0, capn_set16(element, j, 500+j));
    }
  }

  capn_ptr recurse = capn_new_struct(ptr.seg, 0, 2);
  EXPECT_EQ(CAPN_STRUCT, recurse.type);
  EXPECT_EQ(0, recurse.datasz);
  EXPECT_EQ(2, recurse.ptrs);
  EXPECT_EQ(0, capn_setp(recurse, 0, recurse));
  EXPECT_EQ(0, capn_setp(ptr, 4, recurse));

}

static void checkStruct(struct capn *ctx, bool self_loop = true) {
  capn_ptr ptr = capn_getp(capn_root(ctx), 0, 1);
  EXPECT_EQ(CAPN_STRUCT, ptr.type);
  EXPECT_EQ(16, ptr.datasz);
  EXPECT_EQ(6, ptr.ptrs);
  EXPECT_EQ(UINT64_C(0x1011121314151617), capn_read64(ptr, 0));
  EXPECT_EQ(UINT32_C(0x20212223), capn_read32(ptr, 8));
  EXPECT_EQ(0x3031, capn_read16(ptr, 12));
  EXPECT_EQ(0x40, capn_read8(ptr, 14));
  EXPECT_EQ((1 << 6) | (1 << 5) | (1 << 4) | (1 << 2), capn_read8(ptr, 15));

  capn_ptr subStruct = capn_getp(ptr, 0, 1);
  EXPECT_EQ(CAPN_STRUCT, subStruct.type);
  EXPECT_EQ(8, subStruct.datasz);
  EXPECT_EQ(0, subStruct.ptrs);
  EXPECT_EQ(123, capn_read32(subStruct, 0));

  capn_list32 list32 = {capn_getp(ptr, 1, 1)};
  capn_list8 list8 = {list32.p};
  capn_list16 list16 = {list32.p};
  capn_list64 list64 = {list32.p};
  EXPECT_EQ(CAPN_LIST, list32.p.type);
  EXPECT_EQ(3, list32.p.len);
  EXPECT_EQ(4, list32.p.datasz);
  EXPECT_EQ(0, list32.p.ptrs);
  EXPECT_EQ(200, capn_get32(list32, 0));
  EXPECT_EQ(201, capn_get32(list32, 1));
  EXPECT_EQ(202, capn_get32(list32, 2));
  EXPECT_EQ(0, capn_get32(list32, 3));
  EXPECT_EQ(0, capn_get64(list64, 0));
  EXPECT_EQ(201, capn_get8(list8, 1));
  EXPECT_EQ(202, capn_get16(list16, 2));

  capn_ptr list = capn_getp(ptr, 2, 1);
  EXPECT_EQ(CAPN_LIST, list.type);
  EXPECT_EQ(1, list.is_composite_list);
  EXPECT_EQ(4, list.len);
  EXPECT_EQ(8, list.datasz);
  EXPECT_EQ(1, list.ptrs);

  for (int i = 0; i < 4; i++) {
    capn_ptr element = capn_getp(list, i, 1);
    EXPECT_EQ(CAPN_STRUCT, element.type);
    EXPECT_EQ(1, element.is_list_member);
    EXPECT_EQ(8, element.datasz);
    EXPECT_EQ(1, element.ptrs);
    EXPECT_EQ(300+i, capn_read32(element,0));

    capn_ptr subelement = capn_getp(element, 0, 1);
    EXPECT_EQ(CAPN_STRUCT, subelement.type);
    EXPECT_EQ(8, subelement.datasz);
    EXPECT_EQ(0, subelement.ptrs);
    EXPECT_EQ(400+i, capn_read32(subelement, 0));
  }

  list = capn_getp(ptr, 3, 1);
  EXPECT_EQ(CAPN_PTR_LIST, list.type);
  EXPECT_EQ(5, list.len);
  for (int i = 0; i < 5; i++) {
    capn_list16 element = {capn_getp(list, i, 1)};
    EXPECT_EQ(CAPN_LIST, element.p.type);
    EXPECT_EQ(i+1, element.p.len);
    EXPECT_EQ(2, element.p.datasz);
    EXPECT_EQ(0, element.p.ptrs);
    for (int j = 0; j <= i; j++) {
      EXPECT_EQ(500+j, capn_get16(element, j));
    }
  }

  capn_ptr recurse = capn_getp(ptr, 4, 1);
  EXPECT_EQ(CAPN_STRUCT, recurse.type);
  EXPECT_EQ(0, recurse.datasz);
  EXPECT_EQ(2, recurse.ptrs);
  capn_ptr recurse_mbr = capn_getp(recurse, 0, 1);
  if (self_loop) {
    EXPECT_EQ(CAPN_STRUCT, recurse_mbr.type);
    EXPECT_EQ(0, recurse_mbr.datasz);
    EXPECT_EQ(2, recurse_mbr.ptrs);
    EXPECT_EQ(recurse.seg, recurse_mbr.seg);
    EXPECT_EQ(recurse.data, recurse_mbr.data);
  } else {
    EXPECT_EQ(CAPN_NULL, recurse_mbr.type);
  }
  EXPECT_EQ(CAPN_NULL, capn_getp(recurse, 1, 1).type);
}

TEST(WireFormat, StructRoundTrip_OneSegment) {
  Session ctx;
  setupStruct(&ctx.capn);

  // word count:
  //    1  root reference
  //    8  root struct
  //    1  sub message
  //    2  3-element int32 list
  //   13  struct list
  //         1 tag
  //        12 4x struct
  //           1 data segment
  //           1 reference segment
  //           1 sub-struct
  //   11  list list
  //         5 references to sub-lists
  //         6 sub-lists (4x 1 word, 1x 2 words)
  //    2  recurse
  // -----
  //   38
  ASSERT_EQ(1, ctx.capn.segnum);
  EXPECT_EQ(38*8, ctx.capn.seglist->len);

  checkStruct(&ctx.capn);

  struct capn ctx2;
  memset(&ctx2, 0, sizeof(ctx2));
  capn_append_segment(&ctx2, ctx.capn.seglist);
  checkStruct(&ctx2);
}

static struct capn_segment *CreateSmallSegment(void *u, uint32_t id, int sz) {
  sz += sizeof(struct capn_segment);
  struct capn_segment *s = (struct capn_segment*) calloc(1, sz);
  s->data = (char*) (s+1);
  s->cap = sz - sizeof(*s);
  s->user = s;
  return s;
}

static void getSegments(struct capn *c, struct capn_segment **s, size_t num) {
  ASSERT_EQ(num, c->segnum);

  s[0] = c->seglist;
  for (size_t i = 1; i < num; i++) {
    s[i] = s[i-1]->next;
  }

  for (size_t i = 0; i < num; i++) {
    EXPECT_EQ(s[i]->id, i);
  }
}

TEST(WireFormat, StructRoundTrip_OneSegmentPerAllocation) {
  Session ctx;
  ctx.capn.create = &CreateSmallSegment;

  setupStruct(&ctx.capn);

  struct capn_segment *segments[16];
  getSegments(&ctx.capn, segments, 16);

  // Check that each segment has the expected size.  Recall that the first word of each segment will
  // actually be a reference to the first thing allocated within that segment.
  EXPECT_EQ( 8, segments[ 0]->len);  // root ref
  EXPECT_EQ(72, segments[ 1]->len);  // root struct
  EXPECT_EQ(16, segments[ 2]->len);  // sub-struct
  EXPECT_EQ(24, segments[ 3]->len);  // 3-element int32 list
  EXPECT_EQ(80, segments[ 4]->len);  // struct list
  EXPECT_EQ(16, segments[ 5]->len);  // struct list substruct 1
  EXPECT_EQ(16, segments[ 6]->len);  // struct list substruct 2
  EXPECT_EQ(16, segments[ 7]->len);  // struct list substruct 3
  EXPECT_EQ(16, segments[ 8]->len);  // struct list substruct 4
  EXPECT_EQ(48, segments[ 9]->len);  // list list
  EXPECT_EQ(16, segments[10]->len);  // list list sublist 1
  EXPECT_EQ(16, segments[11]->len);  // list list sublist 2
  EXPECT_EQ(16, segments[12]->len);  // list list sublist 3
  EXPECT_EQ(16, segments[13]->len);  // list list sublist 4
  EXPECT_EQ(24, segments[14]->len);  // list list sublist 5
  EXPECT_EQ(24, segments[15]->len);  // recurse struct

  checkStruct(&ctx.capn);

  struct capn ctx2;
  memset(&ctx2, 0, sizeof(ctx2));
  for (size_t i = 0; i < sizeof(segments)/sizeof(segments[0]); i++) {
    capn_append_segment(&ctx2, segments[i]);
  }

  checkStruct(&ctx2);
}

TEST(WireFormat, StructRoundTrip_OneSegmentPerAllocation_NoTag) {
  Session ctx;
  ctx.capn.create = &CreateSmallSegment;

  g_AddTag = 0;
  setupStruct(&ctx.capn);
  g_AddTag = 1;

  struct capn_segment *segments[31];
  getSegments(&ctx.capn, segments, 31);

  // Check that each segment has the expected size. Note that we have plenty
  // of 16 byte double far ptrs.
  EXPECT_EQ( 8, segments[ 0]->len);  // root ref
  EXPECT_EQ(64, segments[ 1]->len);  // root struct
  EXPECT_EQ(16, segments[ 2]->len);  // root struct ptr
  EXPECT_EQ( 8, segments[ 3]->len);  // sub-struct
  EXPECT_EQ(16, segments[ 4]->len);  // sub-struct ptr
  EXPECT_EQ(16, segments[ 5]->len);  // 3-element int32 list
  EXPECT_EQ(16, segments[ 6]->len);  // 3-element int32 list ptr
  EXPECT_EQ(72, segments[ 7]->len);  // struct list
  EXPECT_EQ(16, segments[ 8]->len);  // struct list ptr
  EXPECT_EQ( 8, segments[ 9]->len);  // struct list substruct 1
  EXPECT_EQ(16, segments[10]->len);  // struct list substruct 1 ptr
  EXPECT_EQ( 8, segments[11]->len);  // struct list substruct 2
  EXPECT_EQ(16, segments[12]->len);  // struct list substruct 2 ptr
  EXPECT_EQ( 8, segments[13]->len);  // struct list substruct 3
  EXPECT_EQ(16, segments[14]->len);  // struct list substruct 3 ptr
  EXPECT_EQ( 8, segments[15]->len);  // struct list substruct 4
  EXPECT_EQ(16, segments[16]->len);  // struct list substruct 4 ptr
  EXPECT_EQ(40, segments[17]->len);  // list list
  EXPECT_EQ(16, segments[18]->len);  // list list ptr
  EXPECT_EQ( 8, segments[19]->len);  // list list sublist 1
  EXPECT_EQ(16, segments[20]->len);  // list list sublist 1 ptr
  EXPECT_EQ( 8, segments[21]->len);  // list list sublist 2
  EXPECT_EQ(16, segments[22]->len);  // list list sublist 2 ptr
  EXPECT_EQ( 8, segments[23]->len);  // list list sublist 3
  EXPECT_EQ(16, segments[24]->len);  // list list sublist 3 ptr
  EXPECT_EQ( 8, segments[25]->len);  // list list sublist 4
  EXPECT_EQ(16, segments[26]->len);  // list list sublist 4 ptr
  EXPECT_EQ(16, segments[27]->len);  // list list sublist 5
  EXPECT_EQ(16, segments[28]->len);  // list list sublist 5 ptr
  EXPECT_EQ(16, segments[29]->len);  // recurse struct
  EXPECT_EQ(16, segments[30]->len);  // recurse struct ptr

  checkStruct(&ctx.capn);

  struct capn ctx2;
  memset(&ctx2, 0, sizeof(ctx2));
  for (size_t i = 0; i < sizeof(segments)/sizeof(segments[0]); i++) {
    capn_append_segment(&ctx2, segments[i]);
  }

  checkStruct(&ctx2);
}


static struct capn_segment *CreateSegment64(void *u, uint32_t id, int sz) {
  if (sz < 64) {
    sz = 64;
  }
  sz += sizeof(struct capn_segment);
  struct capn_segment *s = (struct capn_segment*) calloc(1, sz);
  s->data = (char*) (s+1);
  s->cap = sz - sizeof(*s);
  s->user = s;
  return s;
}

TEST(WireFormat, StructRoundTrip_MultipleSegmentsWithMultipleAllocations) {
  Session ctx;
  ctx.capn.create = &CreateSegment64;

  setupStruct(&ctx.capn);

  // Verify that we made 6 segments.
  ASSERT_EQ(6, ctx.capn.segnum);

  struct capn_segment *segments[6];
  segments[0] = ctx.capn.seglist;
  for (int i = 1; i < 6; i++) {
    segments[i] = segments[i-1]->next;
  }

  for (int i = 0; i < 6; i++) {
    EXPECT_EQ(segments[i]->id, i);
  }

  // Check that each segment has the expected size.  Recall that each object will be prefixed by an
  // extra word if its parent is in a different segment.
  EXPECT_EQ(64, segments[0]->len);  // root ref (8), sub-struct (8+tag), 3-element list (16+tag), list substruct 1 (8+tag)
  EXPECT_EQ(72, segments[1]->len);  // root struct (64+tag)
  EXPECT_EQ(80, segments[2]->len);  // struct list (72+tag)
  EXPECT_EQ(64, segments[3]->len);  // list substruct 2,3,4 3*(8+tag), sublist 3 (8+tag)
  EXPECT_EQ(64, segments[4]->len);  // list list (40+tag), sublist 1,2 2*8
  EXPECT_EQ(64, segments[5]->len);  // sublist 4 (8+tag), 5 (16+tag), recurse struct (16+tag)

  checkStruct(&ctx.capn);

  struct capn ctx2;
  memset(&ctx2, 0, sizeof(ctx2));
  for (size_t i = 0; i < sizeof(segments)/sizeof(segments[0]); i++) {
    capn_append_segment(&ctx2, segments[i]);
  }

  checkStruct(&ctx2);
}

TEST(WireFormat, CopyStruct) {
  Session ctx1, ctx2, ctx3;
  setupStruct(&ctx1.capn);
  checkStruct(&ctx1.capn);

  /* The recurse struct points at itself. C++ 1.6.1 refuses the copy:
   * "Message is too deeply-nested or contains cycles". */
  capn_ptr src = capn_getp(capn_root(&ctx1.capn), 0, 1);
  EXPECT_EQ(-1, capn_setp(capn_root(&ctx2.capn), 0, src));

  capn_ptr recurse = capn_getp(src, 4, 1);
  ASSERT_EQ(CAPN_STRUCT, recurse.type);
  memset(recurse.data, 0, 8);
  EXPECT_EQ(0, capn_setp(capn_root(&ctx3.capn), 0, src));
  checkStruct(&ctx3.capn, false);
}

TEST(Alignment, SegmentSizeMultipleOf8) {
  /* ARM/Sparc (and 32-bit x86): sizeof(capn_segment) must be a multiple of 8.
   * lib/capn-malloc.c check_segment_alignment is the compile-time twin. */
  EXPECT_EQ(size_t{0}, sizeof(struct capn_segment) % 8);
}

TEST(Alignment, SegmentFieldOffsets) {
  EXPECT_EQ(size_t{0}, offsetof(struct capn_segment, data) % 8);
  EXPECT_EQ(size_t{0}, offsetof(struct capn_segment, len) % 8);
  EXPECT_EQ(size_t{0}, offsetof(struct capn_segment, cap) % 8);
  EXPECT_EQ(size_t{0}, offsetof(struct capn_segment, user) % 8);
}

TEST(Alignment, MallocSegmentData) {
  struct capn c;
  capn_init_malloc(&c);
  capn_ptr root = capn_root(&c);
  ASSERT_TRUE(root.seg != NULL);
  EXPECT_EQ(uintptr_t{0}, reinterpret_cast<uintptr_t>(root.seg) % 8);
  EXPECT_EQ(uintptr_t{0}, reinterpret_cast<uintptr_t>(root.seg->data) % 8);
  capn_free(&c);
}

TEST(Alignment, MallocSegmentDefaultMinSize) {
  /* create() rounds the first small write up to CAPN_CREATE_MIN_SZ (4096). */
  struct capn c;
  capn_init_malloc(&c);
  capn_ptr root = capn_root(&c);
  ASSERT_TRUE(root.seg != NULL);
  size_t alloc = root.seg->cap + sizeof(struct capn_segment);
  EXPECT_EQ(size_t{4096}, alloc);
  EXPECT_EQ(size_t{0}, alloc % 4096);
  capn_free(&c);
}

TEST(Alignment, MallocSegmentRoundsUpTo4096) {
  struct capn c;
  capn_init_malloc(&c);
  capn_ptr root = capn_root(&c);
  ASSERT_TRUE(root.seg != NULL);
  /* 5000 data bytes plus list tag do not fit in the first 4096-byte
   * segment, so create() allocates a second and rounds it up. */
  capn_list8 big = capn_new_list8(root.seg, 5000);
  ASSERT_EQ(CAPN_LIST, big.p.type);
  ASSERT_TRUE(big.p.seg != NULL);
  size_t alloc = big.p.seg->cap + sizeof(struct capn_segment);
  EXPECT_EQ(size_t{0}, alloc % 4096);
  EXPECT_GE(alloc, size_t{4096});
  capn_free(&c);
}

TEST(Alignment, ForeignSegmentCountDoesNotRequestGigabytes) {
  /* 16 full segments are already on the message. The new object
   * is 8 bytes. One doubling of the 4096 byte floor is 8192 bytes.
   * The segment header rounds that allocation to 12288 bytes.
   * The step comes from the previous segment of this session.
   * A foreign segment has no step, so segment id 16 asks for 12288
   * bytes. A from-scratch step of 16 asks calloc for 268439552 bytes.
   * A from-scratch step of 19 asks for 2147487744 bytes. */
  struct capn c;
  struct capn_segment segs[16];
  unsigned char bufs[16][64];
  capn_ptr root, obj;
  size_t alloc;
  int i;

  capn_init_malloc(&c);
  for (i = 0; i < 16; i++) {
    memset(&segs[i], 0, sizeof segs[i]);
    memset(bufs[i], 0, 64);
    segs[i].data = (char *) bufs[i];
    segs[i].cap = 64;
    segs[i].len = 64;
    capn_append_segment(&c, &segs[i]);
  }
  root = capn_root(&c);
  ASSERT_TRUE(root.seg != NULL);
  obj = capn_new_struct(root.seg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, obj.type);
  ASSERT_TRUE(obj.data != NULL);
  ASSERT_TRUE(obj.seg != NULL);
  ASSERT_NE(obj.seg, root.seg);
  alloc = obj.seg->cap + sizeof(struct capn_segment);
  EXPECT_EQ(size_t{12288}, alloc);
  capn_free(&c);
}

static size_t segment_alloc(const struct capn_segment *s) {
  return s->cap + sizeof(*s);
}

static void fill_segment(struct capn_segment *s) {
  s->len = s->cap;
}

/* From-scratch totals on this ABI: 4096, 12288, 20480, 36864, 69632.
 * The allocation after 8 segments is 1052672 bytes. */
static const size_t kFloorCurve[] = {
  4096, 12288, 20480, 36864, 69632
};

TEST(Alignment, AnotherSessionDoesNotRaiseTheFloor) {
  /* 8 segments built on one session store step 7 on the last
   * segment. A second session with 19 foreign segments asks for
   * 12288 bytes. The first session's next segment, id 8, asks for
   * 1052672 bytes. */
  struct capn built, held;
  struct capn_segment segs[19];
  unsigned char bufs[19][64];
  capn_ptr obj;
  int i;

  capn_init_malloc(&built);
  obj = capn_root(&built);
  ASSERT_TRUE(obj.seg != NULL);
  EXPECT_EQ(kFloorCurve[0], segment_alloc(obj.seg));
  fill_segment(obj.seg);
  for (i = 1; i < 8; i++) {
    obj = capn_new_struct(built.lastseg, 8, 0);
    ASSERT_EQ(CAPN_STRUCT, obj.type);
    ASSERT_EQ((uint32_t) i, obj.seg->id);
    if (i < 5) {
      EXPECT_EQ(kFloorCurve[i], segment_alloc(obj.seg));
    }
    fill_segment(obj.seg);
  }
  ASSERT_EQ(8u, built.segnum);

  capn_init_malloc(&held);
  for (i = 0; i < 19; i++) {
    memset(&segs[i], 0, sizeof segs[i]);
    memset(bufs[i], 0, 64);
    segs[i].data = (char *) bufs[i];
    segs[i].cap = 64;
    segs[i].len = 64;
    capn_append_segment(&held, &segs[i]);
  }
  obj = capn_new_struct(held.seglist, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, obj.type);
  EXPECT_EQ(size_t{12288}, segment_alloc(obj.seg));

  obj = capn_new_struct(built.lastseg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, obj.type);
  EXPECT_EQ(8u, obj.seg->id);
  EXPECT_EQ(size_t{1052672}, segment_alloc(obj.seg));

  capn_free(&built);
  capn_free(&held);
}

TEST(Alignment, InterleavedSessionsDoubleOnTheirOwn) {
  struct capn a, b;
  capn_ptr pa, pb;
  int i;

  capn_init_malloc(&a);
  capn_init_malloc(&b);
  pa = capn_root(&a);
  pb = capn_root(&b);
  ASSERT_TRUE(pa.seg != NULL);
  ASSERT_TRUE(pb.seg != NULL);
  EXPECT_EQ(kFloorCurve[0], segment_alloc(pa.seg));
  EXPECT_EQ(kFloorCurve[0], segment_alloc(pb.seg));
  fill_segment(pa.seg);
  fill_segment(pb.seg);
  for (i = 1; i < 5; i++) {
    pa = capn_new_struct(a.lastseg, 8, 0);
    pb = capn_new_struct(b.lastseg, 8, 0);
    ASSERT_EQ(CAPN_STRUCT, pa.type);
    ASSERT_EQ(CAPN_STRUCT, pb.type);
    EXPECT_EQ(kFloorCurve[i], segment_alloc(pa.seg)) << i;
    EXPECT_EQ(kFloorCurve[i], segment_alloc(pb.seg)) << i;
    fill_segment(pa.seg);
    fill_segment(pb.seg);
  }
  capn_free(&a);
  capn_free(&b);
}

TEST(Alignment, CopyTreeDoesNotRestartTheFloor) {
  struct capn dst, src;
  capn_ptr child, slot, next;

  capn_init_malloc(&dst);
  capn_init_malloc(&src);
  child = capn_new_struct(capn_root(&src).seg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, child.type);
  fill_segment(capn_root(&dst).seg);
  slot = capn_new_struct(dst.lastseg, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, slot.type);
  EXPECT_EQ(kFloorCurve[1], segment_alloc(slot.seg));
  ASSERT_EQ(0, capn_setp(slot, 0, child));
  ASSERT_EQ(2u, dst.segnum);
  fill_segment(dst.lastseg);
  next = capn_new_struct(dst.lastseg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, next.type);
  EXPECT_EQ(kFloorCurve[2], segment_alloc(next.seg));
  capn_free(&dst);
  capn_free(&src);
}

/* 30-bit signed pointer offset is [-2^29, 2^29-1] words. */
static const int64_t kPtrOffMinWords = -(INT64_C(1) << 29);
static const int64_t kPtrOffMaxWords = (INT64_C(1) << 29) - 1;

TEST(WireFormat, WritePtrTagOverflowDoesNotWrite) {
  uint64_t word = UINT64_C(0xdeadbeefcafebabe);
  capn_ptr p;
  memset(&p, 0, sizeof(p));
  p.type = CAPN_STRUCT;
  p.datasz = 8;
  p.ptrs = 0;

  EXPECT_EQ(-1, write_ptr_tag((char *)&word, p, (kPtrOffMinWords - 1) * 8));
  EXPECT_EQ(UINT64_C(0xdeadbeefcafebabe), word);

  EXPECT_EQ(-1, write_ptr_tag((char *)&word, p, (kPtrOffMaxWords + 1) * 8));
  EXPECT_EQ(UINT64_C(0xdeadbeefcafebabe), word);

  EXPECT_EQ(0, write_ptr_tag((char *)&word, p, kPtrOffMinWords * 8));
  EXPECT_NE(UINT64_C(0xdeadbeefcafebabe), word);
  word = UINT64_C(0xdeadbeefcafebabe);
  EXPECT_EQ(0, write_ptr_tag((char *)&word, p, kPtrOffMaxWords * 8));
  EXPECT_NE(UINT64_C(0xdeadbeefcafebabe), word);
}

TEST(WireFormat, NullStructPointerEncodesAsNull) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr outer = capn_new_struct(root.seg, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, outer.type);
  ASSERT_EQ(0, capn_set_root(&ctx.capn, outer));

  capn_ptr nil;
  memset(&nil, 0, sizeof(nil));
  EXPECT_EQ(0, capn_setp(outer, 0, nil));
  EXPECT_EQ(CAPN_NULL, capn_getp(outer, 0, 1).type);

  /* Present-looking struct metadata with no payload must still encode as
   * null, not a far/copy of a NULL data pointer. */
  capn_ptr hollow;
  memset(&hollow, 0, sizeof(hollow));
  hollow.type = CAPN_STRUCT;
  hollow.datasz = 8;
  EXPECT_EQ(0, capn_setp(outer, 0, hollow));
  EXPECT_EQ(CAPN_NULL, capn_getp(outer, 0, 1).type);
}

TEST(WireFormat, EmptyStructEncodesAsOffsetMinusOne) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr outer = capn_new_struct(root.seg, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, outer.type);
  ASSERT_EQ(0, capn_set_root(&ctx.capn, outer));

  capn_ptr empty = capn_new_struct(outer.seg, 0, 0);
  ASSERT_EQ(CAPN_STRUCT, empty.type);
  ASSERT_TRUE(empty.data != NULL);
  EXPECT_EQ(0, empty.datasz);
  EXPECT_EQ(0, empty.ptrs);
  EXPECT_EQ(0, capn_setp(outer, 0, empty));

  /* Spec: null is all-zero; a real empty struct is A=0 B=-1 C=D=0. */
  uint64_t word = capn_flip64(*(uint64_t *)(outer.data + outer.datasz));
  EXPECT_EQ(UINT64_C(0xFFFFFFFC), word);

  capn_ptr got = capn_getp(outer, 0, 1);
  EXPECT_EQ(CAPN_STRUCT, got.type);
  EXPECT_EQ(0, got.datasz);
  EXPECT_EQ(0, got.ptrs);
}

TEST(WireFormat, WritePtrTagNegativeOffsetRoundTrip) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr behind = capn_new_struct(root.seg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, behind.type);
  EXPECT_EQ(0, capn_write64(behind, 0, UINT64_C(0x0102030405060708)));

  capn_ptr holder = capn_new_struct(behind.seg, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, holder.type);
  EXPECT_LT(behind.data, holder.data);
  EXPECT_EQ(0, capn_setp(holder, 0, behind));

  capn_ptr got = capn_getp(holder, 0, 1);
  EXPECT_EQ(CAPN_STRUCT, got.type);
  EXPECT_EQ(8, got.datasz);
  EXPECT_EQ(UINT64_C(0x0102030405060708), capn_read64(got, 0));
}

TEST(WireFormat, BoundsOkRange) {
  char pad[18] = {0};
  char *buf = pad + 1;
  struct capn_segment s;
  memset(&s, 0, sizeof(s));
  s.data = buf;
  s.len = 16;

  EXPECT_NE(0, bounds_ok(&s, buf, 16));
  EXPECT_NE(0, bounds_ok(&s, buf, 0));
  EXPECT_NE(0, bounds_ok(&s, buf + 16, 0));
  EXPECT_NE(0, bounds_ok(&s, buf + 8, 8));
  EXPECT_EQ(0, bounds_ok(&s, buf + 16, 1));
  EXPECT_EQ(0, bounds_ok(&s, buf, 17));
  EXPECT_EQ(0, bounds_ok(&s, buf + 8, 9));
  EXPECT_EQ(0, bounds_ok(&s, pad, 1));
  EXPECT_EQ(0, bounds_ok(NULL, buf, 1));
  EXPECT_EQ(0, bounds_ok(&s, NULL, 0));
  EXPECT_EQ(0, bounds_ok(&s, buf, (size_t) -1));
}

TEST(WireFormat, ReadPtrRejectsOOBPointerWord) {
  AlignedData<1> data = {{0}};
  struct capn_segment seg;
  struct capn ctx;
  capn_ptr p;
  memset(&seg, 0, sizeof(seg));
  seg.data = (char*) data.bytes;
  seg.len = seg.cap = sizeof(data.bytes);
  memset(&ctx, 0, sizeof(ctx));
  capn_append_segment(&ctx, &seg);

  p = read_ptr(&seg, seg.data + (ptrdiff_t)seg.len, CAPN_NESTING_DEFAULT);
  EXPECT_EQ(CAPN_NULL, p.type);
  p = read_ptr(&seg, seg.data - 8, CAPN_NESTING_DEFAULT);
  EXPECT_EQ(CAPN_NULL, p.type);
  p = read_ptr(NULL, seg.data, CAPN_NESTING_DEFAULT);
  EXPECT_EQ(CAPN_NULL, p.type);
}

TEST(WireFormat, GetpHugeOffsetIsNull) {
  AlignedData<2> data = {{
    /* struct, offset = 0x00FFFFFF words, dataSize = 1 */
    0xfc, 0xff, 0xff, 0x03, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
  }};
  struct capn_segment seg;
  struct capn ctx;
  capn_ptr p;
  memset(&seg, 0, sizeof(seg));
  seg.data = (char*) data.bytes;
  seg.len = seg.cap = sizeof(data.bytes);
  memset(&ctx, 0, sizeof(ctx));
  capn_append_segment(&ctx, &seg);

  p = capn_getp(capn_root(&ctx), 0, 1);
  EXPECT_EQ(CAPN_NULL, p.type);
}

/* encoding.html List(Bool): C=1, bits packed little-endian (bit 0 = LSB).
 * A list pointer with offset 0, C=1, D=10 is 0x0000005100000001
 * (LE bytes 01 00 00 00 51 00 00 00). Bits 0, 3, 9 set produce 0x09, 0x02. */
TEST(WireFormat, BitListRawDecode) {
  AlignedData<2> data = {{
    0x01, 0x00, 0x00, 0x00, 0x51, 0x00, 0x00, 0x00,
    0x09, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
  }};
  struct capn_segment seg;
  struct capn ctx;
  memset(&seg, 0, sizeof(seg));
  seg.data = (char*) data.bytes;
  seg.len = seg.cap = sizeof(data.bytes);
  memset(&ctx, 0, sizeof(ctx));
  capn_append_segment(&ctx, &seg);

  capn_list1 bits = {capn_getp(capn_root(&ctx), 0, 1)};
  EXPECT_EQ(CAPN_BIT_LIST, bits.p.type);
  EXPECT_EQ(10, bits.p.len);
  EXPECT_EQ(1, capn_get1(bits, 0));
  EXPECT_EQ(0, capn_get1(bits, 1));
  EXPECT_EQ(0, capn_get1(bits, 2));
  EXPECT_EQ(1, capn_get1(bits, 3));
  EXPECT_EQ(0, capn_get1(bits, 8));
  EXPECT_EQ(1, capn_get1(bits, 9));
  EXPECT_EQ(0, capn_get1(bits, 10));
}

TEST(WireFormat, BitListGetpInnerMember) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_list1 bits = capn_new_list1(root.seg, 10);
  ASSERT_EQ(CAPN_BIT_LIST, bits.p.type);
  EXPECT_EQ(10, bits.p.len);
  EXPECT_EQ(0, capn_set1(bits, 0, 1));
  EXPECT_EQ(0, capn_set1(bits, 3, 1));
  EXPECT_EQ(0, capn_set1(bits, 9, 1));

  capn_ptr inner = capn_getp(bits.p, 3, 0);
  EXPECT_EQ(CAPN_BIT_LIST, inner.type);
  EXPECT_EQ(1, inner.is_list_member);
  EXPECT_EQ(1, inner.len);
  capn_list1 one = {inner};
  EXPECT_EQ(1, capn_get1(one, 0));
  EXPECT_EQ(0, capn_get1(one, 1));
  EXPECT_EQ(0, capn_set1(one, 0, 0));
  EXPECT_EQ(0, capn_get1(bits, 3));
  EXPECT_EQ(0, capn_set1(one, 0, 1));
  EXPECT_EQ(1, capn_get1(bits, 3));

  capn_ptr zero = capn_getp(bits.p, 1, 1);
  EXPECT_EQ(CAPN_BIT_LIST, zero.type);
  EXPECT_EQ(1, zero.is_list_member);
  capn_list1 z = {zero};
  EXPECT_EQ(0, capn_get1(z, 0));

  EXPECT_EQ(CAPN_NULL, capn_getp(bits.p, 10, 0).type);
  EXPECT_EQ(CAPN_NULL, capn_getp(bits.p, -1, 0).type);
  EXPECT_EQ(1, capn_get1(bits, 3));
}

TEST(WireFormat, BitListSetpCopiesBit) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_list1 src = capn_new_list1(root.seg, 8);
  capn_list1 dst = capn_new_list1(root.seg, 8);
  ASSERT_EQ(CAPN_BIT_LIST, src.p.type);
  ASSERT_EQ(CAPN_BIT_LIST, dst.p.type);
  EXPECT_EQ(0, capn_set1(src, 2, 1));
  EXPECT_EQ(0, capn_set1(src, 5, 1));
  EXPECT_EQ(0, capn_set1(dst, 0, 1));
  EXPECT_EQ(0, capn_set1(dst, 7, 1));

  EXPECT_EQ(0, capn_setp(dst.p, 1, capn_getp(src.p, 2, 0)));
  EXPECT_EQ(0, capn_setp(dst.p, 4, capn_getp(src.p, 5, 0)));
  EXPECT_EQ(0, capn_setp(dst.p, 7, capn_getp(src.p, 0, 0)));

  EXPECT_EQ(1, capn_get1(dst, 0));
  EXPECT_EQ(1, capn_get1(dst, 1));
  EXPECT_EQ(0, capn_get1(dst, 2));
  EXPECT_EQ(1, capn_get1(dst, 4));
  EXPECT_EQ(0, capn_get1(dst, 7));

  capn_ptr nil;
  memset(&nil, 0, sizeof(nil));
  EXPECT_EQ(0, capn_setp(dst.p, 0, nil));
  EXPECT_EQ(0, capn_get1(dst, 0));

  EXPECT_EQ(-1, capn_setp(dst.p, 8, capn_getp(src.p, 2, 0)));
  EXPECT_EQ(-1, capn_setp(dst.p, -1, capn_getp(src.p, 2, 0)));
  EXPECT_EQ(1, capn_get1(dst, 1));
}

TEST(WireFormat, BitListSetpRejectsBadTgtLeavesBits) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_list1 bits = capn_new_list1(root.seg, 4);
  capn_ptr junk = capn_new_ptr_list(root.seg, 1);
  EXPECT_EQ(0, capn_set1(bits, 0, 1));
  EXPECT_EQ(0, capn_set1(bits, 2, 1));

  EXPECT_EQ(-1, capn_setp(bits.p, 1, junk));
  EXPECT_EQ(1, capn_get1(bits, 0));
  EXPECT_EQ(0, capn_get1(bits, 1));
  EXPECT_EQ(1, capn_get1(bits, 2));
  EXPECT_EQ(0, capn_get1(bits, 3));
}

TEST(WireFormat, BitListSetpIntoStructPointer) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr holder = capn_new_struct(root.seg, 0, 1);
  capn_list1 bits = capn_new_list1(root.seg, 11);
  ASSERT_EQ(CAPN_STRUCT, holder.type);
  EXPECT_EQ(0, capn_set1(bits, 1, 1));
  EXPECT_EQ(0, capn_set1(bits, 8, 1));
  EXPECT_EQ(0, capn_set1(bits, 10, 1));
  EXPECT_EQ(0, capn_setp(holder, 0, bits.p));
  EXPECT_EQ(0, capn_set_root(&ctx.capn, holder));

  capn_list1 got = {capn_getp(holder, 0, 1)};
  EXPECT_EQ(CAPN_BIT_LIST, got.p.type);
  EXPECT_EQ(11, got.p.len);
  EXPECT_EQ(0, capn_get1(got, 0));
  EXPECT_EQ(1, capn_get1(got, 1));
  EXPECT_EQ(1, capn_get1(got, 8));
  EXPECT_EQ(1, capn_get1(got, 10));
}

TEST(WireFormat, BitListSetpInnerIntoPointerField) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr holder = capn_new_struct(root.seg, 0, 1);
  capn_list1 bits = capn_new_list1(root.seg, 8);
  EXPECT_EQ(0, capn_set1(bits, 3, 1));
  EXPECT_EQ(0, capn_setp(holder, 0, capn_getp(bits.p, 3, 0)));

  capn_list1 got = {capn_getp(holder, 0, 1)};
  EXPECT_EQ(CAPN_BIT_LIST, got.p.type);
  EXPECT_EQ(1, got.p.len);
  EXPECT_EQ(0, got.p.is_list_member);
  EXPECT_EQ(1, capn_get1(got, 0));

  EXPECT_EQ(0, capn_setp(holder, 0, capn_getp(bits.p, 1, 0)));
  got.p = capn_getp(holder, 0, 1);
  EXPECT_EQ(CAPN_BIT_LIST, got.p.type);
  EXPECT_EQ(1, got.p.len);
  EXPECT_EQ(0, capn_get1(got, 0));
}

TEST(WireFormat, BitListCopyAcrossSession) {
  Session a, b;
  capn_ptr src_root = capn_root(&a.capn);
  capn_ptr src = capn_new_struct(src_root.seg, 0, 1);
  capn_list1 bits = capn_new_list1(src.seg, 5);
  EXPECT_EQ(0, capn_set1(bits, 0, 1));
  EXPECT_EQ(0, capn_set1(bits, 4, 1));
  EXPECT_EQ(0, capn_setp(src, 0, bits.p));
  EXPECT_EQ(0, capn_set_root(&a.capn, src));

  capn_ptr dst_root = capn_root(&b.capn);
  EXPECT_EQ(0, capn_setp(dst_root, 0, capn_getp(src_root, 0, 1)));
  capn_list1 got = {capn_getp(capn_getp(dst_root, 0, 1), 0, 1)};
  EXPECT_EQ(CAPN_BIT_LIST, got.p.type);
  EXPECT_EQ(5, got.p.len);
  EXPECT_EQ(1, capn_get1(got, 0));
  EXPECT_EQ(0, capn_get1(got, 1));
  EXPECT_EQ(1, capn_get1(got, 4));
}

TEST(WireFormat, BitListWritePtrTag) {
  uint64_t word = 0;
  capn_ptr p;
  memset(&p, 0, sizeof(p));
  p.type = CAPN_BIT_LIST;
  p.len = 10;
  p.datasz = 2;
  EXPECT_EQ(0, write_ptr_tag((char *)&word, p, 0));
  EXPECT_EQ(UINT64_C(0x5100000001), capn_flip64(word));
}

TEST(WireFormat, Get1Set1OnAnEightByteList) {
  /* C++ 1.6.1 reads List(UInt64) {1, 0, 1} as List(Bool) [1, 0, 0]:
   * element i is bit i of the body. After bit 1 is set the words are
   * {3, 0, 1} and C++ reads [1, 1, 0]. */
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr list = capn_new_list(root.seg, 3, 8, 0);
  ASSERT_EQ(CAPN_LIST, list.type);
  ASSERT_EQ(0u, list.is_composite_list);
  for (int i = 0; i < 3; i++) {
    capn_ptr el = capn_getp(list, i, 0);
    ASSERT_EQ(CAPN_STRUCT, el.type);
    EXPECT_EQ(0, capn_write1(el, 0, i != 1));
  }
  capn_list1 as_bits = {list};
  EXPECT_EQ(1, capn_get1(as_bits, 0));
  EXPECT_EQ(0, capn_get1(as_bits, 1));
  EXPECT_EQ(0, capn_get1(as_bits, 2));
  EXPECT_EQ(0, capn_set1(as_bits, 1, 1));
  EXPECT_EQ(1, capn_get1(as_bits, 1));
  EXPECT_EQ(0, capn_get1(as_bits, 2));
  EXPECT_EQ(3, capn_read8(capn_getp(list, 0, 0), 0));
  EXPECT_EQ(0, capn_read8(capn_getp(list, 1, 0), 0));
  EXPECT_EQ(1, capn_read8(capn_getp(list, 2, 0), 0));
}

TEST(WireFormat, Get1Set1OnCompositeList) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr list = capn_new_list(root.seg, 3, 8, 1);
  ASSERT_EQ(CAPN_LIST, list.type);
  ASSERT_EQ(1u, list.is_composite_list);
  for (int i = 0; i < 3; i++) {
    capn_ptr el = capn_getp(list, i, 0);
    ASSERT_EQ(CAPN_STRUCT, el.type);
    EXPECT_EQ(0, capn_write1(el, 0, i != 1));
  }
  capn_list1 as_bits = {list};
  EXPECT_EQ(1, capn_get1(as_bits, 0));
  EXPECT_EQ(0, capn_get1(as_bits, 1));
  EXPECT_EQ(1, capn_get1(as_bits, 2));
  EXPECT_EQ(0, capn_set1(as_bits, 1, 1));
  EXPECT_EQ(1, capn_get1(as_bits, 1));
  EXPECT_EQ(1, capn_read8(capn_getp(list, 1, 0), 0) & 1);
}

static uint64_t list_ptr_word(capn_ptr holder) {
  return capn_flip64(*(uint64_t *)(holder.data + holder.datasz));
}

static void expect_list_c(capn_ptr holder, uint64_t c) {
  uint64_t word = list_ptr_word(holder);
  EXPECT_EQ(UINT64_C(1), word & 3u);
  EXPECT_EQ(c, (word >> 32) & 7u);
}

TEST(WireFormat, NewStructListIsAlwaysComposite) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr holder = capn_new_struct(root.seg, 0, 1);
  capn_ptr list = capn_new_struct_list(holder.seg, 3, 8, 0);
  ASSERT_EQ(CAPN_LIST, list.type);
  EXPECT_EQ(1, list.is_composite_list);
  EXPECT_EQ(3, list.len);
  EXPECT_EQ(8, list.datasz);
  EXPECT_EQ(0, list.ptrs);
  ASSERT_EQ(0, capn_setp(holder, 0, list));
  expect_list_c(holder, 7);
  ASSERT_NE(static_cast<char *>(NULL), list.data);
  uint64_t tag = capn_flip64(*(uint64_t *)(list.data - 8));
  EXPECT_EQ(UINT64_C(3), (tag >> 2) & UINT64_C(0x3fffffff));
  EXPECT_EQ(UINT64_C(1), (tag >> 32) & 0xffffu);
  EXPECT_EQ(UINT64_C(0), tag >> 48);
}

TEST(WireFormat, EmptyStructListEncodesCompositeC7) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr holder = capn_new_struct(root.seg, 0, 1);
  TestLists_Struct0_list list = new_TestLists_Struct0_list(holder.seg, 4);
  ASSERT_EQ(CAPN_LIST, list.p.type);
  ASSERT_EQ(0, capn_setp(holder, 0, list.p));
  ASSERT_EQ(0, capn_set_root(&ctx.capn, holder));

  expect_list_c(holder, 7);
  ASSERT_EQ(1, list.p.is_composite_list);
  ASSERT_NE(static_cast<char *>(NULL), list.p.data);
  uint64_t tag = capn_flip64(*(uint64_t *)(list.p.data - 8));
  EXPECT_EQ(UINT64_C(0), tag & 3u);
  EXPECT_EQ(UINT64_C(4), (tag >> 2) & UINT64_C(0x3fffffff));
  EXPECT_EQ(UINT64_C(0), (tag >> 32) & 0xffffu);
  EXPECT_EQ(UINT64_C(0), tag >> 48);
}

TEST(WireFormat, VoidListStaysC0) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr holder = capn_new_struct(root.seg, 0, 1);
  capn_ptr list = capn_new_list(holder.seg, 5, 0, 0);
  ASSERT_EQ(CAPN_LIST, list.type);
  EXPECT_EQ(0, list.is_composite_list);
  ASSERT_EQ(0, capn_setp(holder, 0, list));
  expect_list_c(holder, 0);
  uint64_t word = list_ptr_word(holder);
  EXPECT_EQ(UINT64_C(5), word >> 35);
}

TEST(WireFormat, PrimitiveListHelpersKeepElementSize) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr holder = capn_new_struct(root.seg, 0, 1);

  capn_list1 bits = capn_new_list1(holder.seg, 10);
  ASSERT_EQ(0, capn_setp(holder, 0, bits.p));
  expect_list_c(holder, 1);

  capn_list8 b8 = capn_new_list8(holder.seg, 3);
  ASSERT_EQ(0, capn_setp(holder, 0, b8.p));
  expect_list_c(holder, 2);

  capn_list16 b16 = capn_new_list16(holder.seg, 3);
  ASSERT_EQ(0, capn_setp(holder, 0, b16.p));
  expect_list_c(holder, 3);

  capn_list32 b32 = capn_new_list32(holder.seg, 3);
  ASSERT_EQ(0, capn_setp(holder, 0, b32.p));
  expect_list_c(holder, 4);

  capn_list64 b64 = capn_new_list64(holder.seg, 3);
  ASSERT_EQ(0, capn_setp(holder, 0, b64.p));
  expect_list_c(holder, 5);
}

TEST(Runtime, SetDataEmptyVsNull) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr s = capn_new_struct(root.seg, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, s.type);
  ASSERT_EQ(0, capn_setp(root, 0, s));

  capn_data nil;
  memset(&nil, 0, sizeof(nil));
  ASSERT_EQ(0, capn_set_data(s, 0, nil));
  EXPECT_EQ(CAPN_NULL, capn_getp(s, 0, 1).type);
  EXPECT_EQ(CAPN_NULL, capn_get_data(s, 0).p.type);

  capn_data empty;
  empty.p = capn_new_list8(root.seg, 0).p;
  ASSERT_EQ(CAPN_LIST, empty.p.type);
  ASSERT_EQ(0, empty.p.len);
  ASSERT_TRUE(empty.p.data != NULL);
  ASSERT_EQ(0, capn_set_data(s, 0, empty));
  capn_ptr got = capn_getp(s, 0, 1);
  EXPECT_EQ(CAPN_LIST, got.type);
  EXPECT_EQ(1, got.datasz);
  EXPECT_EQ(0, got.len);
  capn_data rd = capn_get_data(s, 0);
  EXPECT_EQ(CAPN_LIST, rd.p.type);
  EXPECT_EQ(0, rd.p.len);

  uint8_t bytes[] = {1, 2, 3};
  capn_list8 lst = capn_new_list8(root.seg, 3);
  ASSERT_EQ(3, capn_setv8(lst, 0, bytes, 3));
  capn_data payload;
  payload.p = lst.p;
  ASSERT_EQ(0, capn_set_data(s, 0, payload));
  rd = capn_get_data(s, 0);
  EXPECT_EQ(3, rd.p.len);
  uint8_t out[3];
  ASSERT_EQ(3, capn_getv8((capn_list8){rd.p}, 0, out, 3));
  EXPECT_EQ(0, memcmp(out, bytes, 3));
}

TEST(WireFormat, Get1Set1OnPtrListOfStructs) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr list = capn_new_ptr_list(root.seg, 2);
  capn_ptr a = capn_new_struct(root.seg, 8, 0);
  capn_ptr b = capn_new_struct(root.seg, 8, 0);
  EXPECT_EQ(0, capn_write1(a, 0, 1));
  EXPECT_EQ(0, capn_write1(b, 0, 0));
  EXPECT_EQ(0, capn_setp(list, 0, a));
  EXPECT_EQ(0, capn_setp(list, 1, b));

  capn_list1 as_bits = {list};
  EXPECT_EQ(1, capn_get1(as_bits, 0));
  EXPECT_EQ(0, capn_get1(as_bits, 1));
  EXPECT_EQ(0, capn_set1(as_bits, 1, 1));
  EXPECT_EQ(1, capn_get1(as_bits, 1));
  EXPECT_EQ(1, capn_read8(capn_getp(list, 1, 1), 0) & 1);
}

TEST(WireFormat, Get32OnPtrListOfOneWordStructs) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr list = capn_new_ptr_list(root.seg, 1);
  ASSERT_EQ(CAPN_PTR_LIST, list.type);
  ASSERT_EQ(1, list.len);

  capn_ptr el = capn_new_struct(list.seg, 8, 0);
  ASSERT_EQ(CAPN_STRUCT, el.type);
  EXPECT_EQ(8, el.datasz);
  EXPECT_EQ(0, el.ptrs);
  EXPECT_EQ(0, capn_write32(el, 0, UINT32_C(0xA1B2C3D4)));
  EXPECT_EQ(0, capn_setp(list, 0, el));

  capn_list32 list32 = {list};
  EXPECT_EQ(UINT32_C(0xA1B2C3D4), capn_get32(list32, 0));
}

int main(int argc, char *argv[]) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

TEST(WireFormat, SetpCopiesSameSessionFarPointerIntoTheNamedSlot) {
  Session ctx;
  ctx.capn.create = &CreateSmallSegment;

  capn_ptr root = capn_new_struct(capn_root(&ctx.capn).seg, 8, 2);
  ASSERT_EQ(CAPN_STRUCT, root.type);
  ASSERT_EQ(0, capn_set_root(&ctx.capn, root));
  ASSERT_EQ(0, capn_write64(root, 0, 0x1122334455667788ULL));

  capn_text word = {3, "far", NULL};
  ASSERT_EQ(0, capn_set_text(root, 0, word));

  capn_ptr slot = capn_getp(root, 0, 0);
  ASSERT_EQ(CAPN_FAR_POINTER, slot.type);
  ASSERT_EQ(0, capn_setp(root, 1, slot));

  EXPECT_EQ(0x1122334455667788ULL, capn_read64(root, 0));
  capn_text def = {0, NULL, NULL};
  capn_text got = capn_get_text(root, 1, def);
  ASSERT_EQ(3, got.len);
  EXPECT_EQ(0, memcmp(got.str, "far", 3));
}

TEST(WireFormat, SetpDeepCopiesAFarPointerInsteadOfAliasingIt) {
  Session ctx;
  ctx.capn.create = &CreateSmallSegment;

  capn_ptr root = capn_new_struct(capn_root(&ctx.capn).seg, 8, 2);
  ASSERT_EQ(CAPN_STRUCT, root.type);
  ASSERT_EQ(0, capn_set_root(&ctx.capn, root));
  capn_text word = {3, "far", NULL};
  ASSERT_EQ(0, capn_set_text(root, 0, word));

  capn_ptr slot = capn_getp(root, 0, 0);
  ASSERT_EQ(CAPN_FAR_POINTER, slot.type);
  ASSERT_NE(nullptr, slot.data);
  uint64_t raw = 0;
  memcpy(&raw, slot.data, sizeof raw);
  unsigned kind = (unsigned)(capn_flip64(raw) & 7);
  /* FAR_PTR is 2 and DOUBLE_PTR is 6; both have (word & 3) == 2. */
  EXPECT_TRUE(kind == 2 || kind == 6);

  ASSERT_EQ(0, capn_setp(root, 1, slot));

  capn_text def = {0, NULL, NULL};
  capn_text orig = capn_get_text(root, 0, def);
  capn_text copy = capn_get_text(root, 1, def);
  ASSERT_EQ(3, orig.len);
  ASSERT_EQ(3, copy.len);
  EXPECT_NE(orig.str, copy.str) << "the two slots alias one object";
  const_cast<char *>(orig.str)[0] = 'X';
  EXPECT_EQ('f', copy.str[0]);
  EXPECT_EQ(0, memcmp(copy.str, "far", 3));
}

/* A pointer-list element is a pointer word.
 * follow 1 reads that word. follow 0 returns the slot struct.
 * The byte list is what the read produces. */
TEST(WireFormat, GetpFollowsAPointerListElement) {
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  capn_ptr list = capn_new_ptr_list(root.seg, 1);
  capn_text word = {2, "hi", NULL};
  capn_ptr got;
  capn_ptr slot;

  ASSERT_EQ(CAPN_PTR_LIST, list.type);
  ASSERT_EQ(0, capn_set_text(list, 0, word));
  got = capn_getp(list, 0, 1);
  ASSERT_EQ(CAPN_LIST, got.type);
  ASSERT_EQ(1, got.datasz);
  ASSERT_GE(got.len, 2);
  EXPECT_EQ('h', got.data[0]);
  EXPECT_EQ('i', got.data[1]);
  slot = capn_getp(list, 0, 0);
  EXPECT_EQ(CAPN_STRUCT, slot.type);
  EXPECT_EQ(0, slot.datasz);
  EXPECT_EQ(1, slot.ptrs);
}

/* Copying a composite list follows each element's pointer.
 * capn_getp on the element follows the pointer inside it.
 * resolve 0 on that pointer leaves the far word, and the integer is absent. */
TEST(WireFormat, CopyFollowsAListElementPointer) {
  Session src, dst;
  capn_ptr list, el, inner, holder, copied, cel, got;

  src.capn.create = &CreateSmallSegment;
  list = capn_new_struct_list(capn_root(&src.capn).seg, 1, 0, 1);
  ASSERT_EQ(CAPN_LIST, list.type);
  ASSERT_EQ(1, list.is_composite_list);
  el = capn_getp(list, 0, 0);
  ASSERT_EQ(CAPN_STRUCT, el.type);
  inner = capn_new_struct(capn_root(&src.capn).seg, 8, 0);
  ASSERT_EQ(0, capn_write32(inner, 0, 7));
  ASSERT_EQ(0, capn_setp(el, 0, inner));
  holder = capn_new_struct(capn_root(&dst.capn).seg, 0, 1);
  ASSERT_EQ(0, capn_setp(holder, 0, list));
  copied = capn_getp(holder, 0, 1);
  ASSERT_EQ(CAPN_LIST, copied.type);
  cel = capn_getp(copied, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, cel.type);
  got = capn_getp(cel, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, got.type) << "follow 0 leaves the pointer word";
  EXPECT_EQ(7, capn_read32(got, 0));
  EXPECT_NE(inner.data, got.data);
}

/* The list element lives in one segment and the integer lives in another.
 * The element pointer is a far word. The copy writes 11 into the destination.
 * A copy that leaves the far word reads a different value. */
TEST(WireFormat, CopyKeepsAFarElementInteger) {
  Session src, dst;
  capn_ptr list, el, inner, raw, holder, copied, cel, got;

  src.capn.create = &CreateSmallSegment;
  list = capn_new_struct_list(capn_root(&src.capn).seg, 1, 0, 1);
  ASSERT_EQ(CAPN_LIST, list.type);
  el = capn_getp(list, 0, 0);
  ASSERT_EQ(CAPN_STRUCT, el.type);
  inner = capn_new_struct(capn_root(&src.capn).seg, 8, 0);
  ASSERT_NE(el.seg, inner.seg);
  ASSERT_EQ(0, capn_write32(inner, 0, 11));
  ASSERT_EQ(0, capn_setp(el, 0, inner));
  raw = capn_getp(el, 0, 0);
  ASSERT_EQ(CAPN_FAR_POINTER, raw.type);
  holder = capn_new_struct(capn_root(&dst.capn).seg, 0, 1);
  ASSERT_EQ(0, capn_setp(holder, 0, list));
  copied = capn_getp(holder, 0, 1);
  ASSERT_EQ(CAPN_LIST, copied.type);
  cel = capn_getp(copied, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, cel.type);
  got = capn_getp(cel, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, got.type);
  EXPECT_EQ(11, capn_read32(got, 0));
  EXPECT_NE(inner.data, got.data);
}

/* The copy loop reads element 0, then steps the cursor.
 * Each element has data and a pointer, so the loop uses that read.
 * Two elements carry different integers. The copy keeps that order. */
TEST(WireFormat, CopyReadsTheListElementAtOffsetZero) {
  Session src, dst;
  capn_ptr list, el0, el1, holder, copied, c0, c1;

  src.capn.create = &CreateSmallSegment;
  list = capn_new_struct_list(capn_root(&src.capn).seg, 2, 8, 1);
  ASSERT_EQ(CAPN_LIST, list.type);
  ASSERT_TRUE(list.datasz != 0 && list.ptrs != 0);
  el0 = capn_getp(list, 0, 0);
  el1 = capn_getp(list, 1, 0);
  ASSERT_EQ(CAPN_STRUCT, el0.type);
  ASSERT_EQ(CAPN_STRUCT, el1.type);
  ASSERT_EQ(0, capn_write32(el0, 0, 3));
  ASSERT_EQ(0, capn_write32(el1, 0, 9));
  holder = capn_new_struct(capn_root(&dst.capn).seg, 0, 1);
  ASSERT_EQ(0, capn_setp(holder, 0, list));
  copied = capn_getp(holder, 0, 1);
  ASSERT_EQ(CAPN_LIST, copied.type);
  ASSERT_EQ(2, copied.len);
  c0 = capn_getp(copied, 0, 0);
  c1 = capn_getp(copied, 1, 0);
  ASSERT_EQ(CAPN_STRUCT, c0.type);
  ASSERT_EQ(CAPN_STRUCT, c1.type);
  EXPECT_EQ(3, capn_read32(c0, 0));
  EXPECT_EQ(9, capn_read32(c1, 0));
  EXPECT_NE(el0.data, c0.data);
  EXPECT_NE(el1.data, c1.data);
}

TEST(WireFormat, SetpDropsAFarPointerThatDoesNotResolve) {
  Session ctx;
  capn_ptr root = capn_new_struct(capn_root(&ctx.capn).seg, 0, 2);
  ASSERT_EQ(CAPN_STRUCT, root.type);
  /* Double-far (low bits 6, so low two bits look like a single far)
   * aimed at a segment that does not exist. */
  uint64_t bad = capn_flip64(6ull | (0xffffull << 32));
  memcpy(root.data + root.datasz, &bad, sizeof bad);

  capn_ptr slot = capn_getp(root, 0, 0);
  ASSERT_EQ(CAPN_FAR_POINTER, slot.type);
  ASSERT_EQ(0, capn_setp(root, 1, slot));

  uint64_t dst = 1;
  memcpy(&dst, root.data + root.datasz + 8, sizeof dst);
  EXPECT_EQ(0ull, dst);
}
TEST(ListAccess, VectorOffsetsAreInElements) {
  Session ctx;
  capn_list64 l64 = capn_new_list64(capn_root(&ctx.capn).seg, 4);
  capn_list32 l32 = capn_new_list32(capn_root(&ctx.capn).seg, 4);
  capn_list16 l16 = capn_new_list16(capn_root(&ctx.capn).seg, 4);
  for (int i = 0; i < 4; i++) {
    capn_set64(l64, i, 100 + i);
    capn_set32(l32, i, 200 + i);
    capn_set16(l16, i, 300 + i);
  }

  uint64_t b64[2];
  uint32_t b32[2];
  uint16_t b16[2];
  EXPECT_EQ(2, capn_getv64(l64, 1, b64, 2));
  EXPECT_EQ(101u, b64[0]);
  EXPECT_EQ(102u, b64[1]);
  EXPECT_EQ(2, capn_getv32(l32, 2, b32, 2));
  EXPECT_EQ(202u, b32[0]);
  EXPECT_EQ(203u, b32[1]);
  EXPECT_EQ(2, capn_getv16(l16, 1, b16, 2));
  EXPECT_EQ(301u, b16[0]);
  EXPECT_EQ(302u, b16[1]);

  const uint64_t w64[2] = {7, 8};
  EXPECT_EQ(2, capn_setv64(l64, 2, w64, 2));
  EXPECT_EQ(100u, capn_get64(l64, 0));
  EXPECT_EQ(101u, capn_get64(l64, 1));
  EXPECT_EQ(7u, capn_get64(l64, 2));
  EXPECT_EQ(8u, capn_get64(l64, 3));

  /* Past the end the count is clamped; before the start or past it is an error. */
  EXPECT_EQ(1, capn_getv64(l64, 3, b64, 2));
  EXPECT_EQ(0, capn_getv64(l64, 4, b64, 2));
  EXPECT_EQ(-1, capn_getv64(l64, 5, b64, 2));
  EXPECT_EQ(-1, capn_getv64(l64, -1, b64, 2));
  EXPECT_EQ(-1, capn_getv64(l64, 0, b64, -1));
  EXPECT_EQ(-1, capn_setv64(l64, -1, w64, 2));
}

/* setv on a list of one width and on a composite list of 3-word
 * elements. Guard words sit before, between and after the two lists.
 * Only the requested elements change. C++ 1.6.1 reads the first field
 * of each composite element for a List(UIntN), which getv matches. */
template <typename T, typename L>
static void setv_guarded(int (*setv)(L, int, const T *, int),
                         int (*getv)(L, int, T *, int), const char *tag) {
  const int w = (int) sizeof(T);
  Session ctx;
  struct capn_segment *seg = capn_root(&ctx.capn).seg;
  capn_ptr before = capn_new_list(seg, 1, 8, 0);
  capn_ptr flat = capn_new_list(seg, 6, w, 0);
  capn_ptr mid = capn_new_list(seg, 1, 8, 0);
  capn_ptr wide = capn_new_list(seg, 4, 16, 1);
  capn_ptr after = capn_new_list(seg, 1, 8, 0);
  ASSERT_EQ(CAPN_LIST, wide.type);
  memset(before.data, 0xA5, 8);
  memset(mid.data, 0xA5, 8);
  memset(after.data, 0xA5, 8);
  memset(flat.data, 0x5A, (size_t) 6 * w);
  memset(wide.data, 0x5A, (size_t) 4 * 24);
  std::vector<uint8_t> want(seg->data, seg->data + seg->len);

  T src[10];
  for (int i = 0; i < 10; i++)
    src[i] = (T) (0x0807060504030201ull * (uint64_t) (i + 1));
  auto put = [&](const char *at, T v) {
    size_t o = (size_t) (at - seg->data);
    for (int b = 0; b < w; b++)
      want[o + b] = (uint8_t) ((uint64_t) v >> (8 * b));
  };

  EXPECT_EQ(4, setv(L{flat}, 2, src, 10)) << tag;
  EXPECT_EQ(0, setv(L{flat}, 6, src, 1)) << tag;
  EXPECT_EQ(-1, setv(L{flat}, 7, src, 1)) << tag;
  EXPECT_EQ(-1, setv(L{flat}, -1, src, 1)) << tag;
  EXPECT_EQ(-1, setv(L{flat}, 0, src, -1)) << tag;
  EXPECT_EQ(3, setv(L{wide}, 1, src, 3)) << tag;
  EXPECT_EQ(-1, setv(L{wide}, -1, src, 1)) << tag;
  EXPECT_EQ(-1, setv(L{wide}, 5, src, 1)) << tag;
  for (int k = 0; k < 4; k++)
    put(flat.data + (size_t) (2 + k) * w, src[k]);
  for (int k = 0; k < 3; k++)
    put(wide.data + (size_t) (1 + k) * 24, src[k]);
  EXPECT_EQ(want, std::vector<uint8_t>(seg->data, seg->data + seg->len)) << tag;

  T fill;
  memset(&fill, 0x5A, sizeof(fill));
  T out[10];
  EXPECT_EQ(5, getv(L{flat}, 1, out, 10)) << tag;
  EXPECT_EQ(fill, out[0]) << tag;
  for (int k = 0; k < 4; k++)
    EXPECT_EQ(src[k], out[1 + k]) << tag;
  EXPECT_EQ(4, getv(L{wide}, 0, out, 10)) << tag;
  EXPECT_EQ(fill, out[0]) << tag;
  for (int k = 0; k < 3; k++)
    EXPECT_EQ(src[k], out[1 + k]) << tag;
}

/* The width 1 form of setv_guarded. A bit list of 40 sits between 2
 * guard words, and the read goes into a buffer with a guard byte on each
 * side. Only the requested bits change on either side. */
TEST(ListAccess, BitVectorsChangeOnlyTheRequestedBits) {
  Session ctx;
  struct capn_segment *seg = capn_root(&ctx.capn).seg;
  capn_ptr before = capn_new_list(seg, 1, 8, 0);
  capn_list1 l = capn_new_list1(seg, 40);
  capn_ptr after = capn_new_list(seg, 1, 8, 0);
  ASSERT_EQ(CAPN_BIT_LIST, l.p.type);
  memset(before.data, 0xA5, 8);
  memset(l.p.data, 0x5A, 5);
  memset(after.data, 0xA5, 8);
  std::vector<uint8_t> want(seg->data, seg->data + seg->len);
  const size_t at = (size_t) (l.p.data - seg->data);
  const uint8_t src[4] = {0x11, 0x22, 0x3c, 0x44};

  EXPECT_EQ(20, capn_setv1(l, 8, src, 20));
  want[at + 1] = 0x11;
  want[at + 2] = 0x22;
  want[at + 3] = (uint8_t) ((0x5A & 0xf0) | (0x3c & 0x0f));
  EXPECT_EQ(8, capn_setv1(l, 32, src, 20));
  want[at + 4] = 0x11;
  EXPECT_EQ(0, capn_setv1(l, 40, src, 1));
  EXPECT_EQ(-1, capn_setv1(l, 48, src, 1));
  EXPECT_EQ(-1, capn_setv1(l, -8, src, 1));
  EXPECT_EQ(-1, capn_setv1(l, 3, src, 1));
  EXPECT_EQ(-1, capn_setv1(l, 0, src, -1));
  EXPECT_EQ(want, std::vector<uint8_t>(seg->data, seg->data + seg->len));

  uint8_t out[8];
  memset(out, 0xC3, sizeof out);
  EXPECT_EQ(20, capn_getv1(l, 8, out + 1, 20));
  EXPECT_EQ(0xC3, out[0]);
  EXPECT_EQ(0x11, out[1]);
  EXPECT_EQ(0x22, out[2]);
  EXPECT_EQ((0xC3 & 0xf0) | (0x3c & 0x0f), out[3]);
  for (int i = 4; i < 8; i++)
    EXPECT_EQ(0xC3, out[i]) << i;
  memset(out, 0xC3, sizeof out);
  EXPECT_EQ(8, capn_getv1(l, 32, out + 1, 20));
  EXPECT_EQ(0x11, out[1]);
  EXPECT_EQ(0xC3, out[0]);
  EXPECT_EQ(0xC3, out[2]);
  memset(out, 0xC3, sizeof out);
  EXPECT_EQ(0, capn_getv1(l, 40, out + 1, 1));
  EXPECT_EQ(-1, capn_getv1(l, 48, out + 1, 1));
  EXPECT_EQ(-1, capn_getv1(l, -8, out + 1, 1));
  EXPECT_EQ(-1, capn_getv1(l, 3, out + 1, 1));
  EXPECT_EQ(-1, capn_getv1(l, 0, out + 1, -1));
  EXPECT_EQ(0xC3, out[1]);
}

TEST(ListAccess, SetvChangesOnlyTheRequestedElements) {
  setv_guarded<uint8_t, capn_list8>(capn_setv8, capn_getv8, "8");
  setv_guarded<uint16_t, capn_list16>(capn_setv16, capn_getv16, "16");
  setv_guarded<uint32_t, capn_list32>(capn_setv32, capn_getv32, "32");
  setv_guarded<uint64_t, capn_list64>(capn_setv64, capn_getv64, "64");
}

TEST(ListAccess, NegativeIndexIsOutOfRange) {
  Session ctx;
  struct capn_segment *seg = capn_root(&ctx.capn).seg;
  capn_list8 l8 = capn_new_list8(seg, 8);
  capn_list1 l1 = capn_new_list1(seg, 8);
  capn_ptr pl = capn_new_ptr_list(seg, 2);
  capn_ptr sl = capn_new_struct_list(seg, 2, 8, 1);

  EXPECT_EQ(0, capn_get8(l8, -1));
  EXPECT_EQ(-1, capn_set8(l8, -1, 1));
  EXPECT_EQ(0, capn_get8(l8, INT32_MIN));
  EXPECT_EQ(-1, capn_set1(l1, -1, 1));
  EXPECT_EQ(CAPN_NULL, capn_getp(pl, -1, 1).type);
  EXPECT_EQ(CAPN_NULL, capn_getp(sl, -1, 0).type);
  EXPECT_EQ(CAPN_NULL, capn_getp(sl, INT32_MIN, 0).type);
  EXPECT_EQ(-1, capn_setp(pl, -1, sl));
  EXPECT_EQ(-1, capn_setp(sl, INT32_MIN, sl));
}

TEST(ListAccess, BitVectorsStayWithinTheRequestedCount) {
  Session ctx;
  capn_list1 l = capn_new_list1(capn_root(&ctx.capn).seg, 64);
  uint8_t pattern[8] = {0xff, 0x0f, 0, 0, 0, 0, 0, 0};
  ASSERT_EQ(64, capn_setv1(l, 0, pattern, 64));

  uint8_t out[8];
  memset(out, 0xaa, sizeof(out));
  EXPECT_EQ(12, capn_getv1(l, 0, out, 12));
  EXPECT_EQ(0xff, out[0]);
  EXPECT_EQ(0xaf, out[1]) << "bits 12 to 15 of the caller's byte changed";
  EXPECT_EQ(0xaa, out[2]) << "read past the requested twelve bits";

  /* A partial last byte must not clobber the bits after it. */
  const uint8_t ones[1] = {0x00};
  EXPECT_EQ(4, capn_setv1(l, 8, ones, 4));
  EXPECT_EQ(0, capn_get1(l, 8));
  EXPECT_EQ(0, capn_get1(l, 11));
  EXPECT_EQ(0, capn_get1(l, 12));
  capn_list1 l2 = capn_new_list1(capn_root(&ctx.capn).seg, 16);
  const uint8_t all[2] = {0xff, 0xff};
  ASSERT_EQ(16, capn_setv1(l2, 0, all, 16));
  const uint8_t zero[1] = {0};
  EXPECT_EQ(4, capn_setv1(l2, 8, zero, 4));
  EXPECT_EQ(0, capn_get1(l2, 11));
  EXPECT_EQ(1, capn_get1(l2, 12)) << "bits past the written count were cleared";
  EXPECT_EQ(-1, capn_getv1(l, -8, out, 8));
  EXPECT_EQ(-1, capn_getv1(l, 0, out, -1));
}

TEST(Stream, SegmentTableReadSizeIsCountedInSizeT) {
  /* The unpacked table after the count word: segnum sizes and the
   * pad. A flat buffer of 4 GiB + 8 bytes declares 2^30 segments,
   * whose table needs 4294967300 more bytes, not 4. */
  EXPECT_EQ((size_t) 4, table_rest(1));
  EXPECT_EQ((size_t) 12, table_rest(2));
  EXPECT_EQ((size_t) 12, table_rest(3));
  EXPECT_EQ((size_t) 0xfffffffcu, table_rest(0x3fffffffu));
  if (sizeof(size_t) > 4) {
    EXPECT_EQ((uint64_t) 4294967300ull, (uint64_t) table_rest(0x40000000u));
    EXPECT_EQ((uint64_t) 17179869180ull, (uint64_t) table_rest(0xffffffffu));
  }
}

TEST(Stream, SegmentTableWriteSizeIsCountedInSizeT) {
  /* A flat buffer of 4 GiB + 8 bytes reads as 2^30 segments. Their
   * table is 4294967304 bytes, which was 8 in 32 bits, and the writer
   * then stored the pad word 4 GiB past the buffer. segnum stands in
   * for that reader here; the 1 segment behind it is never reached. */
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  ASSERT_EQ(CAPN_PTR_LIST, root.type);
  uint32_t real = ctx.capn.segnum;
  uint8_t buf[64];
  memset(buf, 0xa5, sizeof buf);
  ctx.capn.segnum = 0x40000000u;
  EXPECT_EQ(-1, capn_write_mem(&ctx.capn, buf, sizeof buf, 0));
  EXPECT_EQ(-1, capn_write_mem(&ctx.capn, buf, sizeof buf, 1));
  EXPECT_EQ(-1, capn_size(&ctx.capn));
  for (size_t i = 0; i < sizeof buf; i++)
    EXPECT_EQ(0xa5, buf[i]) << i;

  size_t len = 0, sz = 0;
  if (sizeof(size_t) > 4) {
    ASSERT_EQ(0, header_calc(&ctx.capn, &len, &sz));
    EXPECT_EQ((uint64_t) 4294967304ull, (uint64_t) sz);
    ctx.capn.segnum = 0xffffffffu;
    ASSERT_EQ(0, header_calc(&ctx.capn, &len, &sz));
    EXPECT_EQ((uint64_t) 17179869184ull, (uint64_t) sz);
  } else {
    EXPECT_EQ(-1, header_calc(&ctx.capn, &len, &sz));
  }
  ctx.capn.segnum = real;
}

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

static size_t past_int_max_written;

static ssize_t count_write(int, const void *, size_t n) {
  past_int_max_written += n;
  return (ssize_t) n;
}

TEST(Stream, WriteFdRefusesAByteCountPastIntMax) {
  /* capn_write_fd and capn_write_fp return the byte count as an int.
   * A 2 GiB segment frames to 2147483656 bytes, which an int cast
   * turned into -2147483640. The segment is a mapping that is never
   * touched, and /dev/null does not read it. */
  const size_t len = (size_t) 1 << 31;
  void *map = mmap(NULL, len, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (map == MAP_FAILED)
    GTEST_SKIP() << "no 2 GiB mapping";
  int fd = open("/dev/null", O_WRONLY);
  ASSERT_GE(fd, 0);
  struct capn c;
  struct capn_segment seg;
  capn_init_malloc(&c);
  memset(&seg, 0, sizeof seg);
  seg.data = (char *) map;
  seg.len = seg.cap = len;
  capn_append_segment(&c, &seg);
  EXPECT_EQ((int64_t) len + 8, capn_size(&c));
  EXPECT_EQ(-1, capn_write_fd(&c, write, fd, 0));
  past_int_max_written = 0;
  EXPECT_EQ(-1, capn_write_fd(&c, count_write, -1, 0));
  EXPECT_EQ((size_t) 0, past_int_max_written);
  FILE *f = fopen("/dev/null", "wb");
  ASSERT_NE(nullptr, f);
  EXPECT_EQ(-1, capn_write_fp(&c, f, 0));
  fclose(f);
  close(fd);
  capn_free(&c);
  munmap(map, len);
}
#endif

TEST(WireFormat, NewSegmentAfterTheLastIdIsRefused) {
  /* A flat buffer can declare 2^32 - 1 segments. A builder on that
   * session has no id left for another segment, and the count wrapped
   * to 0. segnum stands in for that reader here. */
  Session ctx;
  capn_ptr root = capn_root(&ctx.capn);
  ASSERT_EQ(CAPN_PTR_LIST, root.type);
  uint32_t real = ctx.capn.segnum;
  ctx.capn.segnum = 0xffffffffu;
  capn_ptr big = capn_new_struct(root.seg, 1 << 16, 0);
  EXPECT_EQ(CAPN_NULL, big.type);
  EXPECT_EQ(0xffffffffu, ctx.capn.segnum);
  EXPECT_EQ(nullptr, ctx.capn.seglist->next);
  ctx.capn.segnum = real;
}
