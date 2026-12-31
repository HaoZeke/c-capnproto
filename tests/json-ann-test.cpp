/* json-ann-test.cpp
 *
 * $Json.name, flatten, discriminator, base64 and hex on the dynamic
 * codec. The compact JSON is what JsonCodec emits for the same schema.
 */

#include <gtest/gtest.h>
#include "capnp-cli.h"
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>

/* TSan installs its own allocator during startup. A malloc definition
 * in this binary is what that startup calls, and the process faults.
 * The count stays in the plain and ASan builds. */
#if defined(__has_feature)
#  if __has_feature(thread_sanitizer)
#    define NAME_TAB_COUNT 0
#  endif
#endif
#if defined(__SANITIZE_THREAD__)
#  define NAME_TAB_COUNT 0
#endif
#ifndef NAME_TAB_COUNT
#  define NAME_TAB_COUNT 1
#endif

#if NAME_TAB_COUNT
/* Counts the name table's first allocation. The table is eight pointers,
 * placed when a struct has a second field name. A one-field struct
 * leaves the count at zero. */
static int name_tab_watch;
static int name_tab_hits;
static char name_tab_scratch[8192];
static size_t name_tab_at;
static int name_tab_busy;

static int name_tab_scratch_p(const void *p) {
  const char *c = (const char *)p;
  return c >= name_tab_scratch && c < name_tab_scratch + sizeof name_tab_scratch;
}

static void *name_tab_scratch_alloc(size_t n) {
  void *p;
  n = (n + 15u) & ~(size_t)15u;
  if (n == 0)
    n = 16;
  if (name_tab_at + n > sizeof name_tab_scratch)
    return NULL;
  p = name_tab_scratch + name_tab_at;
  name_tab_at += n;
  return p;
}

extern "C" void *malloc(size_t n) {
  static void *(*real)(size_t) = NULL;
  if (name_tab_busy)
    return name_tab_scratch_alloc(n);
  if (real == NULL) {
    name_tab_busy = 1;
    real = (void *(*)(size_t))dlsym(RTLD_NEXT, "malloc");
    name_tab_busy = 0;
  }
  return real(n);
}

extern "C" void *calloc(size_t m, size_t n) {
  static void *(*real)(size_t, size_t) = NULL;
  void *p;
  if (name_tab_busy)
    return name_tab_scratch_alloc(m * n);
  if (real == NULL) {
    name_tab_busy = 1;
    real = (void *(*)(size_t, size_t))dlsym(RTLD_NEXT, "calloc");
    name_tab_busy = 0;
  }
  p = real(m, n);
  if (name_tab_watch && m == 8 && n == sizeof(void *))
    name_tab_hits++;
  return p;
}

extern "C" void *realloc(void *p, size_t n) {
  static void *(*real)(void *, size_t) = NULL;
  if (name_tab_busy)
    return name_tab_scratch_alloc(n);
  if (real == NULL) {
    name_tab_busy = 1;
    real = (void *(*)(void *, size_t))dlsym(RTLD_NEXT, "realloc");
    name_tab_busy = 0;
  }
  if (name_tab_scratch_p(p))
    p = NULL;
  return real(p, n);
}

extern "C" void free(void *p) {
  static void (*real)(void *) = NULL;
  if (name_tab_busy || name_tab_scratch_p(p))
    return;
  if (real == NULL) {
    name_tab_busy = 1;
    real = (void (*)(void *))dlsym(RTLD_NEXT, "free");
    name_tab_busy = 0;
  }
  real(p);
}
#endif

extern "C" {
#include "capn-dyn.h"
#include "capnp_c.h"
#include "jsonann.capnp.h"
}

namespace {

std::string to_json(const char *in, struct capn_dyn_error *err) {
  struct capn c;
  capn_ptr st;
  std::string out;
  capn_init_malloc(&c);
  if (capn_dyn_from_json(&Doc_dyn, in, strlen(in), capn_root(&c).seg, &st, err) == 0) {
    char *j = capn_dyn_to_json(&Doc_dyn, st, CAPN_DYN_COMPACT);
    if (j != nullptr) {
      out = j;
      free(j);
    }
  }
  capn_free(&c);
  return out;
}

const struct capn_dyn_field *field_of(const struct capn_dyn_struct *s, const char *name) {
  return capn_dyn_find_field(s, name);
}

void expect_repeated(const struct capn_dyn_struct *s, const char *json) {
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  EXPECT_EQ(-1, capn_dyn_from_json(s, json, strlen(json), capn_root(&c).seg, &st, &err))
      << json << " " << err.message;
  EXPECT_STREQ("duplicate JSON key", err.message);
  EXPECT_EQ(-1, err.offset);
  capn_free(&c);

  capn_init_malloc(&c);
  st = capn_new_struct(capn_root(&c).seg, s->data_words * 8, s->pointers);
  ASSERT_NE(CAPN_NULL, st.type);
  out = capn_dyn_to_json(s, st, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = capn_dyn_to_json(s, st, 0);
  EXPECT_EQ(nullptr, out);
  free(out);
  capn_free(&c);
}

std::string recode(const struct capn_dyn_struct *s, const char *json, struct capn_dyn_error *err) {
  struct capn c;
  capn_ptr st;
  std::string out;

  capn_init_malloc(&c);
  memset(err, 0, sizeof *err);
  if (capn_dyn_from_json(s, json, strlen(json), capn_root(&c).seg, &st, err) == 0) {
    char *j = capn_dyn_to_json(s, st, CAPN_DYN_COMPACT);
    if (j != nullptr) {
      out = j;
      free(j);
    }
  }
  capn_free(&c);
  return out;
}

}  // namespace

TEST(JsonAnn, RenamesFlattensAndEncodesData) {
  const char *in =
      "{\"full_name\":\"Ada\",\"age\":3,\"foo\":1,\"bar\":\"b\",\"qux\":\"q\","
      "\"p.a\":\"A\",\"p.bee\":2,\"tagged\":\"left\",\"payload\":\"L\","
      "\"raw\":[1,2],\"b64\":\"YWI=\",\"hx\":\"00ff\",\"hue\":\"verde\","
      "\"nest\":{\"town\":\"Oslo\"},\"kind\":\"n\",\"n\":9}";
  struct capn_dyn_error err;
  memset(&err, 0, sizeof err);
  std::string got = to_json(in, &err);
  ASSERT_FALSE(got.empty()) << err.message << " at " << err.offset;
  EXPECT_EQ(in, got);

  struct capn c;
  capn_ptr st;
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_json(&Doc_dyn, in, strlen(in), capn_root(&c).seg, &st, &err))
      << err.message;
  const struct capn_dyn_field *name = field_of(&Doc_dyn, "fullName");
  const struct capn_dyn_field *age = field_of(&Doc_dyn, "age");
  const struct capn_dyn_field *hue = field_of(&Doc_dyn, "hue");
  const struct capn_dyn_field *b64 = field_of(&Doc_dyn, "b64");
  ASSERT_NE(nullptr, name);
  capn_text t = capn_dyn_get_text(st, name);
  EXPECT_EQ(std::string("Ada"), std::string(t.str, t.len));
  EXPECT_EQ(3u, capn_dyn_get_bits(st, age));
  EXPECT_EQ(1u, capn_dyn_get_bits(st, hue));
  capn_ptr data = capn_dyn_get_ptr(st, b64);
  capn_list8 bytes;
  bytes.p = data;
  ASSERT_EQ(2, capn_len(bytes));
  EXPECT_EQ('a', capn_get8(bytes, 0));
  EXPECT_EQ('b', capn_get8(bytes, 1));
  const struct capn_dyn_field *flat = field_of(&Doc_dyn, "flat");
  ASSERT_NE(nullptr, flat);
  EXPECT_EQ(1u, capn_dyn_get_bits(st, field_of(flat->type.st, "foo")));
  capn_free(&c);
}

TEST(JsonAnn, Base64KeepsKjBytes) {
  struct spec {
    const char *in;
    const char *bytes;
    int n;
    const char *json;
  };
  const char z4[] = {0, 0, 0, 0};
  const char z2[] = {0, 0};
  const struct spec cases[] = {
      {"{\"b64\":\"YWI\"}", "ab", 2,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"b64\":\"YWI=\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
      {"{\"b64\":\"AA==AAAA\"}", z4, 4,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"b64\":\"AAAAAA==\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
      {"{\"b64\":\"AA=A\"}", z2, 2,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"b64\":\"AAA=\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
  };
  int i;
  for (i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
    struct capn c;
    capn_ptr st;
    struct capn_dyn_error err;
    capn_list8 got;
    char *j;
    int k;
    const struct spec *sp = &cases[i];
    memset(&err, 0, sizeof err);
    capn_init_malloc(&c);
    if (capn_dyn_from_json(&Doc_dyn, sp->in, strlen(sp->in), capn_root(&c).seg, &st,
                           &err) != 0) {
      EXPECT_EQ(0, 1) << sp->in << " " << err.message;
      capn_free(&c);
      continue;
    }
    got.p = capn_dyn_get_ptr(st, field_of(&Doc_dyn, "b64"));
    ASSERT_EQ(sp->n, capn_len(got)) << sp->in;
    for (k = 0; k < sp->n; k++)
      EXPECT_EQ((unsigned char)sp->bytes[k], (unsigned char)capn_get8(got, k)) << sp->in;
    j = capn_dyn_to_json(&Doc_dyn, st, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, j) << sp->in;
    EXPECT_EQ(std::string(sp->json), std::string(j)) << sp->in;
    free(j);
    capn_free(&c);
  }
}

TEST(JsonAnn, PaddedBase64Stays) {
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  capn_list8 got;
  char *j;
  const char *in = "{\"b64\":\"YWI=\"}";
  const char *json =
      "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
      "\"b64\":\"YWI=\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}";
  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_json(&Doc_dyn, in, strlen(in), capn_root(&c).seg, &st, &err))
      << err.message;
  got.p = capn_dyn_get_ptr(st, field_of(&Doc_dyn, "b64"));
  ASSERT_EQ(2, capn_len(got));
  EXPECT_EQ('a', capn_get8(got, 0));
  EXPECT_EQ('b', capn_get8(got, 1));
  j = capn_dyn_to_json(&Doc_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, j);
  EXPECT_EQ(std::string(json), std::string(j));
  free(j);
  capn_free(&c);
}

TEST(JsonAnn, HexKeepsKjBytes) {
  struct spec {
    const char *in;
    const char *bytes;
    int n;
    const char *json;
  };
  const char z1[] = {0};
  const struct spec cases[] = {
      {"{\"hx\":\"0\"}", "", 0,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"hx\":\"\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
      {"{\"hx\":\"zz\"}", z1, 1,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"hx\":\"00\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
  };
  int i;
  for (i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
    struct capn c;
    capn_ptr st;
    struct capn_dyn_error err;
    capn_list8 got;
    char *j;
    int k;
    const struct spec *sp = &cases[i];
    memset(&err, 0, sizeof err);
    capn_init_malloc(&c);
    if (capn_dyn_from_json(&Doc_dyn, sp->in, strlen(sp->in), capn_root(&c).seg, &st,
                           &err) != 0) {
      EXPECT_EQ(0, 1) << sp->in << " " << err.message;
      capn_free(&c);
      continue;
    }
    got.p = capn_dyn_get_ptr(st, field_of(&Doc_dyn, "hx"));
    ASSERT_EQ(sp->n, capn_len(got)) << sp->in;
    for (k = 0; k < sp->n; k++)
      EXPECT_EQ((unsigned char)sp->bytes[k], (unsigned char)capn_get8(got, k)) << sp->in;
    j = capn_dyn_to_json(&Doc_dyn, st, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, j) << sp->in;
    EXPECT_EQ(std::string(sp->json), std::string(j)) << sp->in;
    free(j);
    capn_free(&c);
  }
}

TEST(JsonAnn, EvenHexStays) {
  struct spec {
    const char *in;
    const char *bytes;
    int n;
    const char *json;
  };
  const unsigned char ff[] = {0x00, 0xff};
  const struct spec cases[] = {
      {"{\"hx\":\"00FF\"}", (const char *)ff, 2,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"hx\":\"00ff\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
      {"{\"hx\":\"\"}", "", 0,
       "{\"age\":0,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\",\"payload\":\"\","
       "\"hx\":\"\",\"hue\":\"red\",\"nest\":{},\"kind\":\"n\",\"n\":0}"},
  };
  int i;
  for (i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
    struct capn c;
    capn_ptr st;
    struct capn_dyn_error err;
    capn_list8 got;
    char *j;
    int k;
    const struct spec *sp = &cases[i];
    memset(&err, 0, sizeof err);
    capn_init_malloc(&c);
    ASSERT_EQ(0, capn_dyn_from_json(&Doc_dyn, sp->in, strlen(sp->in), capn_root(&c).seg, &st,
                                    &err))
        << sp->in << " " << err.message;
    got.p = capn_dyn_get_ptr(st, field_of(&Doc_dyn, "hx"));
    ASSERT_EQ(sp->n, capn_len(got)) << sp->in;
    for (k = 0; k < sp->n; k++)
      EXPECT_EQ((unsigned char)sp->bytes[k], (unsigned char)capn_get8(got, k)) << sp->in;
    j = capn_dyn_to_json(&Doc_dyn, st, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, j) << sp->in;
    EXPECT_EQ(std::string(sp->json), std::string(j)) << sp->in;
    free(j);
    capn_free(&c);
  }
}

TEST(JsonAnn, DiscriminatorSelectsVoidAndRenamedArm) {
  const char *void_arm =
      "{\"full_name\":\"\",\"age\":0,\"foo\":0,\"bar\":\"\",\"qux\":\"\","
      "\"p.a\":\"\",\"p.bee\":0,\"tagged\":\"right_n\",\"payload\":4,"
      "\"raw\":[],\"b64\":\"\",\"hx\":\"\",\"hue\":\"red\","
      "\"nest\":{\"town\":\"\"},\"kind\":\"v\"}";
  struct capn_dyn_error err;
  memset(&err, 0, sizeof err);
  std::string got = to_json(void_arm, &err);
  ASSERT_FALSE(got.empty()) << err.message << " at " << err.offset;
  EXPECT_EQ(void_arm, got);
}

TEST(JsonAnn, FlattenedDefaultStructStaysImmutable) {
  const char *in = "{\"value\":\"changed\"}";
  struct capn_dyn_error err;
  struct capn c;
  capn_ptr st;
  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_json(&Doc_dyn, in, strlen(in), capn_root(&c).seg, &st, &err))
      << err.message;

  const struct capn_dyn_field *nest = field_of(&Doc_dyn, "defaultNest");
  ASSERT_NE(nullptr, nest);
  const struct capn_dyn_field *value = field_of(nest->type.st, "value");
  ASSERT_NE(nullptr, value);
  capn_text decoded = capn_dyn_get_text(capn_dyn_get_ptr(st, nest), value);
  EXPECT_EQ("changed", std::string(decoded.str, decoded.len));

  capn_ptr empty = capn_new_struct(capn_root(&c).seg, 0, 1);
  capn_text def = capn_dyn_get_text(capn_dyn_get_ptr(empty, nest), value);
  EXPECT_EQ("default", std::string(def.str, def.len));
  capn_free(&c);
}

TEST(JsonAnn, RepeatedJsonKeysFail) {
  expect_repeated(&TwoEmpty_dyn, "{}");
  expect_repeated(&TwoK_dyn, "{}");
  expect_repeated(&ValK_dyn, "{}");
  expect_repeated(&BothEmpty_dyn, "{}");
  expect_repeated(&BothEmptyHueBox_dyn, "{\"hue\":\"\"}");
  expect_repeated(&FlatBoth_dyn, "{}");
}

TEST(JsonAnn, RecursiveEmptyNamesFail) {
  expect_repeated(&RecEmpty_dyn, "{}");
  expect_repeated(&RecEmpty_dyn, "{\"\":1,\"\":2}");
}

TEST(JsonAnn, FlattenCycleWithNullPointersWorks) {
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;

  EXPECT_EQ(0, CycleA_dyn.json_dup);
  EXPECT_EQ(0, CycleB_dyn.json_dup);
  EXPECT_FALSE(recode(&CycleA_dyn, "{}", &err).empty()) << err.message;
  EXPECT_EQ("{\"n\":0}", recode(&CycleA_dyn, "{}", &err)) << err.message;
  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  st = capn_new_struct(capn_root(&c).seg, CycleA_dyn.data_words * 8, CycleA_dyn.pointers);
  ASSERT_NE(CAPN_NULL, st.type);
  c.decode_err = 0;
  out = capn_dyn_to_json(&CycleA_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out) << "encode";
  EXPECT_STREQ("{\"n\":0}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&CycleA_dyn, st, 0);
  ASSERT_NE(nullptr, out) << "pretty";
  EXPECT_STREQ("{\"n\": 0}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

TEST(JsonAnn, DuplicateAfterFullRecordFails) {
  expect_repeated(&WideRoot_dyn, "{}");
}

TEST(JsonAnn, ValueNameHidesTheUnionMember) {
  struct capn_dyn_error err;
  const char *want = "{\"kind\":\"n\",\"payload\":0}";
  EXPECT_EQ(want, recode(&NamedVal_dyn, "{\"kind\":\"n\",\"n\":5}", &err)) << err.message;
  EXPECT_EQ(want, recode(&NamedVal_dyn, "{\"n\":5,\"kind\":\"n\"}", &err)) << err.message;
}

TEST(JsonAnn, UnionMemberSharesAFieldKey) {
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;
  const char *built = "{\"k\":1,\"v\":5}";
  const char *decoded = "{\"k\":1,\"v\":0}";

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  st = capn_new_struct(capn_root(&c).seg, MemberKey_dyn.data_words * 8, MemberKey_dyn.pointers);
  ASSERT_NE(CAPN_NULL, st.type);
  ASSERT_EQ(0, capn_dyn_set_bits(st, field_of(&MemberKey_dyn, "keep"), 1));
  ASSERT_EQ(0, capn_dyn_set_which(&MemberKey_dyn, st, field_of(&MemberKey_dyn, "arm")));
  ASSERT_EQ(0, capn_dyn_set_bits(st, field_of(&MemberKey_dyn, "arm"), 5));
  out = capn_dyn_to_json(&MemberKey_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(built, out);
  free(out);
  out = capn_dyn_to_json(&MemberKey_dyn, st, 0);
  ASSERT_NE(nullptr, out);
  free(out);
  capn_free(&c);

  EXPECT_EQ(decoded, recode(&MemberKey_dyn, built, &err)) << err.message;
}

void expect_decode_repeated(const struct capn_dyn_struct *s, const char *json) {
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  EXPECT_EQ(-1, capn_dyn_from_json(s, json, strlen(json), capn_root(&c).seg, &st, &err))
      << json << " " << err.message;
  EXPECT_STREQ("duplicate JSON key", err.message);
  EXPECT_EQ(-1, err.offset);
  capn_free(&c);
}

char *encode_box(const struct capn_dyn_struct *box, int flags,
                 capn_ptr (*fill)(struct capn_segment *, capn_ptr)) {
  struct capn c;
  capn_ptr st;
  char *out;

  capn_init_malloc(&c);
  st = capn_new_struct(capn_root(&c).seg, box->data_words * 8, box->pointers);
  if (fill != nullptr)
    fill(capn_root(&c).seg, st);
  out = capn_dyn_to_json(box, st, flags);
  capn_free(&c);
  return out;
}

capn_ptr fill_keypair(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *f = field_of(&KeyPairList_dyn, "xs");
  capn_ptr list = capn_new_struct_list(seg, 1, KeyPair_dyn.data_words * 8, KeyPair_dyn.pointers);
  capn_setp(st, (int) f->offset, list);
  return st;
}

capn_ptr fill_huelist(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *f = field_of(&HueList_dyn, "xs");
  capn_list16 list = capn_new_list16(seg, 1);
  capn_set16(list, 0, 0);
  capn_setp(st, (int) f->offset, list.p);
  return st;
}

capn_ptr fill_huefield(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *xs = field_of(&HueFieldList_dyn, "xs");
  const struct capn_dyn_field *hue = field_of(&HueField_dyn, "hue");
  capn_ptr list = capn_new_struct_list(seg, 1, HueField_dyn.data_words * 8, HueField_dyn.pointers);
  capn_ptr elt = capn_getp(list, 0, 0);
  capn_dyn_set_bits(elt, hue, 0);
  capn_setp(st, (int) xs->offset, list);
  return st;
}

capn_ptr fill_holds(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *xs = field_of(&HoldsOtherList_dyn, "xs");
  const struct capn_dyn_field *inner = field_of(&HoldsOther_dyn, "inner");
  capn_ptr list =
      capn_new_struct_list(seg, 1, HoldsOther_dyn.data_words * 8, HoldsOther_dyn.pointers);
  capn_ptr elt = capn_getp(list, 0, 0);
  capn_ptr sub = capn_new_struct(seg, OtherPair_dyn.data_words * 8, OtherPair_dyn.pointers);
  capn_setp(elt, (int) inner->offset, sub);
  capn_setp(st, (int) xs->offset, list);
  return st;
}

capn_ptr fill_self(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *kids = field_of(&SelfList_dyn, "kids");
  const struct capn_dyn_field *n = field_of(&SelfList_dyn, "n");
  capn_ptr list = capn_new_struct_list(seg, 1, SelfList_dyn.data_words * 8, SelfList_dyn.pointers);
  capn_ptr kid = capn_getp(list, 0, 0);
  capn_dyn_set_bits(kid, n, 1);
  capn_setp(st, (int) kids->offset, list);
  capn_dyn_set_bits(st, n, 2);
  return st;
}

void expect_both_encodes_fail(const struct capn_dyn_struct *box,
                              capn_ptr (*fill)(struct capn_segment *, capn_ptr)) {
  char *out = encode_box(box, CAPN_DYN_COMPACT, fill);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = encode_box(box, 0, fill);
  EXPECT_EQ(nullptr, out);
  free(out);
}

TEST(JsonAnn, ListOfRepeatedStructKeysFails) {
  expect_decode_repeated(&KeyPairList_dyn, "{\"xs\":[{}]}");
  expect_both_encodes_fail(&KeyPairList_dyn, fill_keypair);
}

TEST(JsonAnn, ListOfRepeatedEnumNamesFails) {
  expect_decode_repeated(&HueList_dyn, "{\"xs\":[\"\"]}");
  expect_both_encodes_fail(&HueList_dyn, fill_huelist);
}

TEST(JsonAnn, EmptyRepeatedListsMatchBase) {
  struct capn_dyn_error err;
  char *out;

  EXPECT_EQ("{\"xs\":[]}", recode(&KeyPairList_dyn, "{\"xs\":[]}", &err)) << err.message;
  EXPECT_EQ("{\"xs\":[]}", recode(&HueList_dyn, "{\"xs\":[]}", &err)) << err.message;
  out = encode_box(&KeyPairList_dyn, CAPN_DYN_COMPACT, nullptr);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  free(out);
  out = encode_box(&HueList_dyn, CAPN_DYN_COMPACT, nullptr);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  free(out);
}

TEST(JsonAnn, ListElementFieldOfAnotherStructIsChecked) {
  expect_decode_repeated(&HoldsOtherList_dyn, "{\"xs\":[{\"inner\":{}}]}");
  expect_both_encodes_fail(&HoldsOtherList_dyn, fill_holds);
}

TEST(JsonAnn, ListOfTheRootStructWorks) {
  struct capn_dyn_error err;
  char *out;
  const char *json = "{\"kids\":[{\"n\":1}],\"n\":2}";

  EXPECT_EQ(json, recode(&SelfList_dyn, json, &err)) << err.message;
  out = encode_box(&SelfList_dyn, CAPN_DYN_COMPACT, fill_self);
  ASSERT_NE(nullptr, out) << "encode";
  EXPECT_STREQ(json, out);
  free(out);
  out = encode_box(&SelfList_dyn, 0, fill_self);
  ASSERT_NE(nullptr, out) << "pretty";
  free(out);
}

TEST(JsonAnn, TextListOfRepeatedNamesRoundTrips) {
  const char *text = "(xs = [(a = 1, b = 2)])";
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_text(&DupText_dyn, text, strlen(text),
                                 capn_root(&c).seg, &st, &err))
      << err.message;
  out = capn_dyn_to_text(&DupText_dyn, st);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(text, out);
  free(out);
  capn_free(&c);
}

TEST(JsonAnn, GroupOfEmptyNamesRejectsEmptyObject) {
  expect_decode_repeated(&GEmpty_dyn, "{}");
}

TEST(JsonAnn, NamedUnionBothEmptyRejectsEmptyObject) {
  expect_decode_repeated(&NamedBoth_dyn, "{}");
}

TEST(JsonAnn, GroupDiscriminatorClashesWithMember) {
  expect_decode_repeated(&GClash_dyn, "{}");
}

TEST(JsonAnn, FlattenedGroupHoldsAClashingUnion) {
  expect_decode_repeated(&FlatWrap_dyn, "{}");
}

TEST(JsonAnn, AbsentPointerKeepsBase) {
  struct capn_dyn_error err;
  EXPECT_EQ("{}", recode(&AbsentDup_dyn, "{}", &err)) << err.message;
}

TEST(JsonAnn, AbsentUnionGroupKeepsBase) {
  struct capn_dyn_error err;
  EXPECT_EQ("{\"good\":0}", recode(&AbsentArm_dyn, "{}", &err)) << err.message;
  EXPECT_EQ("{\"good\":1}", recode(&AbsentArm_dyn, "{\"good\":1}", &err)) << err.message;
}

TEST(JsonAnn, OneEmptyNameEncodesAndDecodes) {
  struct capn_dyn_error err;
  EXPECT_EQ("{\"\":7}", recode(&OneEmpty_dyn, "{\"\":7}", &err)) << err.message;
}

TEST(JsonAnn, EmptyDiscriminatorNameEncodesAndDecodes) {
  struct capn_dyn_error err;
  EXPECT_EQ("{\"v\":5,\"\":\"n\"}", recode(&DiscEmpty_dyn, "{\"\":\"n\",\"v\":5}", &err))
      << err.message;
}

TEST(JsonAnn, EmptyEnumerantNameEncodesAndDecodes) {
  struct capn_dyn_error err;
  EXPECT_EQ("{\"hue\":\"\"}", recode(&OneHue_dyn, "{\"hue\":\"\"}", &err)) << err.message;
}

TEST(JsonAnn, ListOfStructWithRepeatedEnumNamesFails) {
  expect_decode_repeated(&HueFieldList_dyn, "{\"xs\":[{\"hue\":\"x\"}]}");
  expect_both_encodes_fail(&HueFieldList_dyn, fill_huefield);
}

capn_ptr fill_huegroup(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *g = field_of(&HueGroup_dyn, "g");
  const struct capn_dyn_field *hue = field_of(g->type.st, "hue");
  (void) seg;
  capn_dyn_set_bits(st, hue, 0);
  return st;
}

capn_ptr fill_hueflat(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *g = field_of(&HueFlat_dyn, "g");
  const struct capn_dyn_field *hue = field_of(g->type.st, "hue");
  (void) seg;
  capn_dyn_set_bits(st, hue, 0);
  return st;
}

capn_ptr fill_cycledup(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *xs = field_of(&CycleDupList_dyn, "xs");
  const struct capn_dyn_field *next = field_of(&CycleDup_dyn, "next");
  capn_ptr list = capn_new_struct_list(seg, 1, CycleDup_dyn.data_words * 8,
                                      CycleDup_dyn.pointers);
  capn_ptr elt = capn_getp(list, 0, 0);
  capn_setp(elt, (int) next->offset, elt);
  capn_setp(st, (int) xs->offset, list);
  return st;
}

TEST(JsonAnn, DuplicateEnumInAGroupFails) {
  expect_decode_repeated(&HueGroup_dyn, "{\"g\":{\"hue\":\"x\"}}");
  expect_both_encodes_fail(&HueGroup_dyn, fill_huegroup);
}

TEST(JsonAnn, DuplicateEnumInAFlattenedStructFails) {
  expect_decode_repeated(&HueFlat_dyn, "{\"hue\":\"x\"}");
  expect_both_encodes_fail(&HueFlat_dyn, fill_hueflat);
}

TEST(JsonAnn, PrefixNamesEncodeAndDecode) {
  struct capn_dyn_error err;
  EXPECT_EQ("{\"a\":1,\"ab\":2}", recode(&PrefixNames_dyn, "{\"a\":1,\"ab\":2}", &err))
      << err.message;
}

capn_ptr fill_manydup(struct capn_segment *seg, capn_ptr st) {
  const struct capn_dyn_field *e = field_of(&ManyDup_dyn, "e");
  (void) seg;
  capn_dyn_set_bits(st, e, 256);
  return st;
}

TEST(JsonAnn, NamesPastTheStackBoundary) {
  struct capn_dyn_error err;
  EXPECT_EQ("{\"e\":\"u0\"}", recode(&ManyNames_dyn, "{\"e\":\"u0\"}", &err))
      << err.message;
  EXPECT_EQ("{\"e\":\"u256\"}", recode(&ManyNames_dyn, "{\"e\":\"u256\"}", &err))
      << err.message;
  expect_decode_repeated(&ManyDup_dyn, "{\"e\":\"w0\"}");
  expect_both_encodes_fail(&ManyDup_dyn, fill_manydup);
}

TEST(JsonAnn, DescriptorLayoutMatchesTheBase) {
  if (sizeof(void *) == 8) {
    EXPECT_EQ(56, (int)sizeof(struct capn_dyn_type));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_type, kind));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_type, st));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_type, en));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_type, elem));
    EXPECT_EQ(32, (int)offsetof(struct capn_dyn_type, brand));
    EXPECT_EQ(40, (int)offsetof(struct capn_dyn_type, scope_id));
    EXPECT_EQ(48, (int)offsetof(struct capn_dyn_type, index));

    EXPECT_EQ(144, (int)sizeof(struct capn_dyn_field));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_field, name));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_field, type));
    EXPECT_EQ(64, (int)offsetof(struct capn_dyn_field, offset));
    EXPECT_EQ(68, (int)offsetof(struct capn_dyn_field, discriminant));
    EXPECT_EQ(72, (int)offsetof(struct capn_dyn_field, is_group));
    EXPECT_EQ(80, (int)offsetof(struct capn_dyn_field, default_bits));
    EXPECT_EQ(88, (int)offsetof(struct capn_dyn_field, default_text));
    EXPECT_EQ(96, (int)offsetof(struct capn_dyn_field, default_text_len));
    EXPECT_EQ(104, (int)offsetof(struct capn_dyn_field, json_name));
    EXPECT_EQ(112, (int)offsetof(struct capn_dyn_field, json_flatten));
    EXPECT_EQ(120, (int)offsetof(struct capn_dyn_field, json_prefix));
    EXPECT_EQ(128, (int)offsetof(struct capn_dyn_field, json_data));
    EXPECT_EQ(136, (int)offsetof(struct capn_dyn_field, default_ptr));

    EXPECT_EQ(64, (int)sizeof(struct capn_dyn_struct));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_struct, name));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_struct, id));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_struct, data_words));
    EXPECT_EQ(18, (int)offsetof(struct capn_dyn_struct, pointers));
    EXPECT_EQ(20, (int)offsetof(struct capn_dyn_struct, union_count));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_struct, union_offset));
    EXPECT_EQ(28, (int)offsetof(struct capn_dyn_struct, nfields));
    EXPECT_EQ(32, (int)offsetof(struct capn_dyn_struct, fields));
    EXPECT_EQ(40, (int)offsetof(struct capn_dyn_struct, json_disc_name));
    EXPECT_EQ(48, (int)offsetof(struct capn_dyn_struct, json_disc_value));
    EXPECT_EQ(56, (int)offsetof(struct capn_dyn_struct, json_has_disc));
    EXPECT_EQ(57, (int)offsetof(struct capn_dyn_struct, json_dup));

    EXPECT_EQ(40, (int)sizeof(struct capn_dyn_enum));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_enum, name));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_enum, id));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_enum, n));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_enum, names));
    EXPECT_EQ(32, (int)offsetof(struct capn_dyn_enum, json_names));
  } else if (alignof(uint64_t) == 4) {
    EXPECT_EQ(32, (int)sizeof(struct capn_dyn_type));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_type, kind));
    EXPECT_EQ(4, (int)offsetof(struct capn_dyn_type, st));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_type, en));
    EXPECT_EQ(12, (int)offsetof(struct capn_dyn_type, elem));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_type, brand));
    EXPECT_EQ(20, (int)offsetof(struct capn_dyn_type, scope_id));
    EXPECT_EQ(28, (int)offsetof(struct capn_dyn_type, index));

    EXPECT_EQ(84, (int)sizeof(struct capn_dyn_field));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_field, name));
    EXPECT_EQ(4, (int)offsetof(struct capn_dyn_field, type));
    EXPECT_EQ(36, (int)offsetof(struct capn_dyn_field, offset));
    EXPECT_EQ(40, (int)offsetof(struct capn_dyn_field, discriminant));
    EXPECT_EQ(44, (int)offsetof(struct capn_dyn_field, is_group));
    EXPECT_EQ(48, (int)offsetof(struct capn_dyn_field, default_bits));
    EXPECT_EQ(56, (int)offsetof(struct capn_dyn_field, default_text));
    EXPECT_EQ(60, (int)offsetof(struct capn_dyn_field, default_text_len));
    EXPECT_EQ(64, (int)offsetof(struct capn_dyn_field, json_name));
    EXPECT_EQ(68, (int)offsetof(struct capn_dyn_field, json_flatten));
    EXPECT_EQ(72, (int)offsetof(struct capn_dyn_field, json_prefix));
    EXPECT_EQ(76, (int)offsetof(struct capn_dyn_field, json_data));
    EXPECT_EQ(80, (int)offsetof(struct capn_dyn_field, default_ptr));

    EXPECT_EQ(44, (int)sizeof(struct capn_dyn_struct));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_struct, name));
    EXPECT_EQ(4, (int)offsetof(struct capn_dyn_struct, id));
    EXPECT_EQ(12, (int)offsetof(struct capn_dyn_struct, data_words));
    EXPECT_EQ(14, (int)offsetof(struct capn_dyn_struct, pointers));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_struct, union_count));
    EXPECT_EQ(20, (int)offsetof(struct capn_dyn_struct, union_offset));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_struct, nfields));
    EXPECT_EQ(28, (int)offsetof(struct capn_dyn_struct, fields));
    EXPECT_EQ(32, (int)offsetof(struct capn_dyn_struct, json_disc_name));
    EXPECT_EQ(36, (int)offsetof(struct capn_dyn_struct, json_disc_value));
    EXPECT_EQ(40, (int)offsetof(struct capn_dyn_struct, json_has_disc));
    EXPECT_EQ(41, (int)offsetof(struct capn_dyn_struct, json_dup));

    EXPECT_EQ(24, (int)sizeof(struct capn_dyn_enum));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_enum, name));
    EXPECT_EQ(4, (int)offsetof(struct capn_dyn_enum, id));
    EXPECT_EQ(12, (int)offsetof(struct capn_dyn_enum, n));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_enum, names));
    EXPECT_EQ(20, (int)offsetof(struct capn_dyn_enum, json_names));
  } else {
    EXPECT_EQ(40, (int)sizeof(struct capn_dyn_type));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_type, kind));
    EXPECT_EQ(4, (int)offsetof(struct capn_dyn_type, st));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_type, en));
    EXPECT_EQ(12, (int)offsetof(struct capn_dyn_type, elem));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_type, brand));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_type, scope_id));
    EXPECT_EQ(32, (int)offsetof(struct capn_dyn_type, index));

    EXPECT_EQ(104, (int)sizeof(struct capn_dyn_field));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_field, name));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_field, type));
    EXPECT_EQ(48, (int)offsetof(struct capn_dyn_field, offset));
    EXPECT_EQ(52, (int)offsetof(struct capn_dyn_field, discriminant));
    EXPECT_EQ(56, (int)offsetof(struct capn_dyn_field, is_group));
    EXPECT_EQ(64, (int)offsetof(struct capn_dyn_field, default_bits));
    EXPECT_EQ(72, (int)offsetof(struct capn_dyn_field, default_text));
    EXPECT_EQ(76, (int)offsetof(struct capn_dyn_field, default_text_len));
    EXPECT_EQ(80, (int)offsetof(struct capn_dyn_field, json_name));
    EXPECT_EQ(84, (int)offsetof(struct capn_dyn_field, json_flatten));
    EXPECT_EQ(88, (int)offsetof(struct capn_dyn_field, json_prefix));
    EXPECT_EQ(92, (int)offsetof(struct capn_dyn_field, json_data));
    EXPECT_EQ(96, (int)offsetof(struct capn_dyn_field, default_ptr));

    EXPECT_EQ(48, (int)sizeof(struct capn_dyn_struct));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_struct, name));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_struct, id));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_struct, data_words));
    EXPECT_EQ(18, (int)offsetof(struct capn_dyn_struct, pointers));
    EXPECT_EQ(20, (int)offsetof(struct capn_dyn_struct, union_count));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_struct, union_offset));
    EXPECT_EQ(28, (int)offsetof(struct capn_dyn_struct, nfields));
    EXPECT_EQ(32, (int)offsetof(struct capn_dyn_struct, fields));
    EXPECT_EQ(36, (int)offsetof(struct capn_dyn_struct, json_disc_name));
    EXPECT_EQ(40, (int)offsetof(struct capn_dyn_struct, json_disc_value));
    EXPECT_EQ(44, (int)offsetof(struct capn_dyn_struct, json_has_disc));
    EXPECT_EQ(45, (int)offsetof(struct capn_dyn_struct, json_dup));

    EXPECT_EQ(32, (int)sizeof(struct capn_dyn_enum));
    EXPECT_EQ(0, (int)offsetof(struct capn_dyn_enum, name));
    EXPECT_EQ(8, (int)offsetof(struct capn_dyn_enum, id));
    EXPECT_EQ(16, (int)offsetof(struct capn_dyn_enum, n));
    EXPECT_EQ(20, (int)offsetof(struct capn_dyn_enum, names));
    EXPECT_EQ(24, (int)offsetof(struct capn_dyn_enum, json_names));
  }
  {
    const char *names[] = {"red", "blue", nullptr};
    struct capn_dyn_enum hue =
        {"Hue", 0xaaa26544fad4d7baull, 2, names, nullptr};
    EXPECT_EQ(2, hue.n);
    EXPECT_GE(hue.n, 0);
  }
}

/* The element struct is a group whose type is itself. Encoding an
 * element recurses until the stack ends when the compact loop runs
 * after the duplicate check fails. */
static struct capn_dyn_struct *poison_list(void) {
  static struct capn_dyn_field group_field;
  static struct capn_dyn_struct elem;
  static struct capn_dyn_type elem_type;
  static struct capn_dyn_type list_type;
  static struct capn_dyn_field xs;
  static struct capn_dyn_struct box;
  static int ready = 0;

  if (ready)
    return &box;
  memset(&group_field, 0, sizeof group_field);
  memset(&elem, 0, sizeof elem);
  memset(&elem_type, 0, sizeof elem_type);
  memset(&list_type, 0, sizeof list_type);
  memset(&xs, 0, sizeof xs);
  memset(&box, 0, sizeof box);
  group_field.name = "g";
  group_field.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  group_field.is_group = 1;
  group_field.type.kind = CAPN_DYN_STRUCT;
  group_field.type.st = &elem;
  elem.name = "cycle";
  elem.nfields = 1;
  elem.fields = &group_field;
  elem.json_dup = 1;
  elem_type.kind = CAPN_DYN_STRUCT;
  elem_type.st = &elem;
  list_type.kind = CAPN_DYN_LIST;
  list_type.elem = &elem_type;
  xs.name = "xs";
  xs.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  xs.type = list_type;
  box.name = "box";
  box.pointers = 1;
  box.nfields = 1;
  box.fields = &xs;
  ready = 1;
  return &box;
}

static capn_ptr fill_poison(struct capn_segment *seg, capn_ptr st) {
  capn_ptr list = capn_new_struct_list(seg, 1, 0, 0);
  capn_setp(st, 0, list);
  return st;
}

TEST(JsonAnn, CompactListStopsBeforeACyclicElement) {
  char *out;
  expect_decode_repeated(&CycleDupList_dyn, "{\"xs\":[{}]}");
  out = encode_box(&CycleDupList_dyn, CAPN_DYN_COMPACT, fill_cycledup);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = encode_box(&CycleDupList_dyn, 0, fill_cycledup);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = encode_box(poison_list(), CAPN_DYN_COMPACT, fill_poison);
  EXPECT_EQ(nullptr, out);
  free(out);
}

/* The schema language takes a pointer as a generic parameter. This brand
 * binds ParamBox's parameter to DupEnum or PlainEnum. The test sets the
 * box pointer, so encode and decode reach that parameter. */
struct capn_dyn_struct *branded_box(int repeated) {
  static struct capn_dyn_type dup_ty, plain_ty;
  static struct capn_dyn_scope dup_sc, plain_sc;
  static struct capn_dyn_brand dup_br, plain_br;
  static struct capn_dyn_field dup_field, plain_field;
  static struct capn_dyn_struct dup_box, plain_box;
  static int ready = 0;

  if (!ready) {
    memset(&dup_ty, 0, sizeof dup_ty);
    memset(&plain_ty, 0, sizeof plain_ty);
    memset(&dup_sc, 0, sizeof dup_sc);
    memset(&plain_sc, 0, sizeof plain_sc);
    memset(&dup_br, 0, sizeof dup_br);
    memset(&plain_br, 0, sizeof plain_br);
    memset(&dup_field, 0, sizeof dup_field);
    memset(&plain_field, 0, sizeof plain_field);
    memset(&dup_box, 0, sizeof dup_box);
    memset(&plain_box, 0, sizeof plain_box);
    dup_ty.kind = CAPN_DYN_ENUM;
    dup_ty.en = &DupEnum_dyn;
    plain_ty.kind = CAPN_DYN_ENUM;
    plain_ty.en = &PlainEnum_dyn;
    dup_sc.scope_id = ParamBox_dyn.id;
    dup_sc.nparams = 1;
    dup_sc.params = &dup_ty;
    plain_sc.scope_id = ParamBox_dyn.id;
    plain_sc.nparams = 1;
    plain_sc.params = &plain_ty;
    dup_br.nscopes = 1;
    dup_br.scopes = &dup_sc;
    plain_br.nscopes = 1;
    plain_br.scopes = &plain_sc;
    dup_field.name = "box";
    dup_field.discriminant = CAPN_DYN_NO_DISCRIMINANT;
    dup_field.type.kind = CAPN_DYN_STRUCT;
    dup_field.type.st = &ParamBox_dyn;
    dup_field.type.brand = &dup_br;
    plain_field.name = "box";
    plain_field.discriminant = CAPN_DYN_NO_DISCRIMINANT;
    plain_field.type.kind = CAPN_DYN_STRUCT;
    plain_field.type.st = &ParamBox_dyn;
    plain_field.type.brand = &plain_br;
    dup_box.name = "BoxedDup";
    dup_box.pointers = 1;
    dup_box.nfields = 1;
    dup_box.fields = &dup_field;
    plain_box.name = "BoxedPlain";
    plain_box.pointers = 1;
    plain_box.nfields = 1;
    plain_box.fields = &plain_field;
    ready = 1;
  }
  return repeated ? &dup_box : &plain_box;
}

capn_ptr fill_branded(struct capn_segment *seg, capn_ptr st) {
  capn_ptr inner = capn_new_struct(seg, ParamBox_dyn.data_words * 8, ParamBox_dyn.pointers);
  capn_setp(st, 0, inner);
  return st;
}

TEST(JsonAnn, BrandedParameterEnumRejectsRepeatedNames) {
  struct capn_dyn_error err;
  char *out;
  const char *dup = "{\"box\":{\"value\":\"x\"}}";
  const char *plain = "{\"box\":{\"value\":\"a\"}}";
  const struct capn_dyn_struct *bad = branded_box(1);
  const struct capn_dyn_struct *good = branded_box(0);

  ASSERT_EQ(CAPN_DYN_PARAM, ParamBox_dyn.fields[0].type.kind);
  ASSERT_EQ(ParamBox_dyn.id, ParamBox_dyn.fields[0].type.scope_id);
  ASSERT_LT(DupEnum_dyn.n, 0);
  ASSERT_GT(PlainEnum_dyn.n, 0);

  expect_decode_repeated(bad, dup);
  out = encode_box(bad, CAPN_DYN_COMPACT, fill_branded);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = encode_box(bad, 0, fill_branded);
  EXPECT_EQ(nullptr, out);
  free(out);

  EXPECT_EQ(plain, recode(good, plain, &err)) << err.message;
  out = encode_box(good, CAPN_DYN_COMPACT, fill_branded);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(plain, out);
  free(out);
  out = encode_box(good, 0, fill_branded);
  ASSERT_NE(nullptr, out);
  free(out);
}

/* Cap'n Proto 1.4.0 rejects every one of these on encode and on decode.
 * Top, OtherEarly, OtherLate, DupEarly and DupLate report
 * "inserted row already exists in table".
 * TopRev reports "cyclic JSON flattening detected" because its back
 * edge is the first field of the group. The two empty names are still
 * in that group, so the repeated-key bit is the same in both orders.
 * A flattened child that reaches the cycle passes up that bit and
 * keeps its key set to itself. LateWrap's duplicate sits on an
 * acyclic child after the back edge. */
TEST(JsonAnn, FlattenCyclePropagatesRepeatedKey) {
  EXPECT_EQ(1, Top_dyn.json_dup);
  EXPECT_EQ(1, TopRev_dyn.json_dup);
  EXPECT_EQ(1, OtherEarly_dyn.json_dup);
  EXPECT_EQ(1, OtherLate_dyn.json_dup);
  EXPECT_EQ(1, DupEarly_dyn.json_dup);
  EXPECT_EQ(1, DupLate_dyn.json_dup);
  EXPECT_EQ(1, EarlyBit_dyn.json_dup);
  EXPECT_EQ(1, EarlyWrap_dyn.json_dup);
  EXPECT_EQ(1, LateBit_dyn.json_dup);
  EXPECT_EQ(1, LateWrap_dyn.json_dup);
  EXPECT_EQ(1, AboveLate_dyn.json_dup);
  EXPECT_EQ(1, AboveEarly_dyn.json_dup);
  expect_repeated(&Top_dyn, "{}");
  expect_repeated(&TopRev_dyn, "{}");
  expect_repeated(&OtherEarly_dyn, "{}");
  expect_repeated(&OtherLate_dyn, "{}");
  expect_repeated(&DupEarly_dyn, "{\"\":1,\"\":2}");
  expect_repeated(&DupLate_dyn, "{\"\":1,\"\":2}");
  expect_repeated(&EarlyWrap_dyn, "{}");
  expect_repeated(&LateWrap_dyn, "{}");
  expect_repeated(&AboveLate_dyn, "{}");
  expect_repeated(&AboveEarly_dyn, "{}");
}

/* Readers of capn_dyn_enum.n use the magnitude. A negative count still
 * names two enumerants. The sentinel past that count stays unread. */
TEST(JsonAnn, EnumCountUsesMagnitude) {
  static const char *names[] = {"red", "blue", "SENTINEL", nullptr};
  struct capn_dyn_enum hue = {"Hue", 0x111ull, -2, names, nullptr};
  struct capn_dyn_field field;
  struct capn_dyn_struct box;
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;

  memset(&field, 0, sizeof field);
  memset(&box, 0, sizeof box);
  field.name = "hue";
  field.type.kind = CAPN_DYN_ENUM;
  field.type.en = &hue;
  field.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  box.name = "Box";
  box.id = 0x222ull;
  box.data_words = 1;
  box.nfields = 1;
  box.fields = &field;

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_text(&box, "(hue = red)", strlen("(hue = red)"),
                                 capn_root(&c).seg, &st, &err))
      << err.message;
  out = capn_dyn_to_text(&box, st);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("(hue = red)", out);
  free(out);
  capn_free(&c);

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  EXPECT_NE(0, capn_dyn_from_text(&box, "(hue = SENTINEL)", strlen("(hue = SENTINEL)"),
                                 capn_root(&c).seg, &st, &err));
  capn_free(&c);

  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_json(&box, "{\"hue\":\"blue\"}", strlen("{\"hue\":\"blue\"}"),
                                 capn_root(&c).seg, &st, &err))
      << err.message;
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\":\"blue\"}", out);
  free(out);
  EXPECT_NE(0, capn_dyn_from_json(&box, "{\"hue\":\"SENTINEL\"}", strlen("{\"hue\":\"SENTINEL\"}"),
                                 capn_root(&c).seg, &st, &err));
  capn_free(&c);

  capn_init_malloc(&c);
  st = capn_new_struct(capn_root(&c).seg, box.data_words * 8, box.pointers);
  ASSERT_NE(CAPN_NULL, st.type);
  ASSERT_EQ(0, capn_dyn_set_bits(st, &field, 2));
  out = capn_dyn_to_text(&box, st);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(nullptr, strstr(out, "SENTINEL"));
  EXPECT_NE(nullptr, strstr(out, "(2)"));
  free(out);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(nullptr, strstr(out, "SENTINEL"));
  EXPECT_NE(nullptr, strstr(out, "2"));
  free(out);
  capn_free(&c);
}

/* Cap'n Proto 1.4.0 rejects each of these with "flattened members have
 * the same name and are not mutually exclusive" or "inserted row
 * already exists in table". The R copy declares the same types in the
 * reverse order. */
TEST(JsonAnn, FlattenedKeysJoinTheParent) {
  const struct capn_dyn_struct *rejects[] = {
      &GroupClash_dyn, &GroupClashR_dyn, &SameParent_dyn, &SameParentR_dyn,
      &Sib_dyn, &SibR_dyn, &TwoA_dyn, &TwoAR_dyn,
      &PrefBad_dyn, &PrefBadR_dyn, &PBad_dyn, &PBadR_dyn,
      &Dia1_dyn, &Dia1R_dyn, &FlatTag_dyn, &FlatTagR_dyn,
      &Nest_dyn, &NestR_dyn, &CrossEmpty_dyn, &CrossEmptyR_dyn,
      &SibEmpty_dyn, &SibEmptyR_dyn, &PreEmpty_dyn, &PreEmptyR_dyn,
      &FlatBothU_dyn, &FlatBothUR_dyn, &UFlatBad_dyn, &UFlatBadR_dyn,
  };
  for (const struct capn_dyn_struct *s : rejects) {
    EXPECT_EQ(1, s->json_dup) << s->name;
    expect_repeated(s, "{}");
  }
  expect_repeated(&CrossEmpty_dyn, "{\"\":1,\"\":2}");
  expect_repeated(&SibEmptyR_dyn, "{\"\":1,\"\":2}");
  expect_repeated(&PreEmpty_dyn, "{\"p\":1,\"pb\":2}");
}

/* Two parents flatten one child and each repeats its key "k", so the
 * child's keys must reach the parent that merges them last. Cap'n
 * Proto 1.4.0 rejects all four. */
TEST(JsonAnn, SharedFlattenedChildReachesEveryParent) {
  const struct capn_dyn_struct *rejects[] = {
      &ShareOne_dyn, &ShareTwo_dyn, &ShareOneR_dyn, &ShareTwoR_dyn,
  };
  for (const struct capn_dyn_struct *s : rejects) {
    EXPECT_EQ(1, s->json_dup) << s->name;
    expect_repeated(s, "{}");
  }
  EXPECT_EQ(0, ShareKid_dyn.json_dup);
  EXPECT_EQ(0, ShareKidR_dyn.json_dup);
}

/* Cap'n Proto 1.4.0 accepts these and gives the same JSON. Keys from
 * two flattened members of one union may match. */
TEST(JsonAnn, FlattenedKeysThatDifferAreAccepted) {
  struct row {
    const struct capn_dyn_struct *s;
    const char *in;
    const char *want;
  };
  const struct row rows[] = {
      {&OkParent_dyn, "{\"a\":1,\"b\":2}", "{\"a\":1,\"b\":2}"},
      {&OkParentR_dyn, "{\"a\":1,\"b\":2}", "{\"a\":1,\"b\":2}"},
      {&PrefOk_dyn, "{\"a\":1,\"p.a\":2,\"p.b\":3}", "{\"a\":1,\"p.a\":2,\"p.b\":3}"},
      {&PrefOkR_dyn, "{\"a\":1,\"p.a\":2,\"p.b\":3}", "{\"a\":1,\"p.a\":2,\"p.b\":3}"},
      {&POk_dyn, "{\"a\":1,\"pa\":2}", "{\"a\":1,\"pa\":2}"},
      {&POkR_dyn, "{\"a\":1,\"pa\":2}", "{\"a\":1,\"pa\":2}"},
      {&UniqueParent_dyn, "{\"p\":4}", "{\"p\":4}"},
      {&UniqueParentR_dyn, "{\"p\":4}", "{\"p\":4}"},
      {&OnlyEmpty_dyn, "{\"m\":2,\"\":1}", "{\"\":1,\"m\":2}"},
      {&OnlyEmptyR_dyn, "{\"\":1,\"m\":2}", "{\"m\":2,\"\":1}"},
      {&NestOk_dyn, "{\"n\":3,\"g\":{\"\":1,\"b\":2}}", "{\"n\":3,\"g\":{\"\":1,\"b\":2}}"},
      {&NestOkR_dyn, "{\"n\":3,\"g\":{\"\":1,\"b\":2}}", "{\"g\":{\"b\":2,\"\":1},\"n\":3}"},
      {&DiscEmptyC_dyn, "{\"v\":5,\"\":\"n\"}", "{\"v\":5,\"\":\"n\"}"},
      {&DiscEmptyCR_dyn, "{\"\":\"t\",\"t\":\"x\"}", "{\"v\":0,\"\":\"t\",\"t\":\"x\"}"},
      {&FlatCtl_dyn, "{\"n\":3,\"\":1}", "{\"n\":3,\"\":1}"},
      {&FlatCtlR_dyn, "{\"n\":3,\"\":1}", "{\"n\":3,\"\":1}"},
      {&OneEmptyC_dyn, "{\"\":7}", "{\"\":7}"},
      {&OneEmptyCR_dyn, "{\"\":7}", "{\"\":7}"},
  };
  struct capn_dyn_error err;

  for (const struct row &r : rows) {
    EXPECT_EQ(0, r.s->json_dup) << r.s->name;
    EXPECT_EQ(r.want, recode(r.s, r.in, &err)) << r.s->name << " " << err.message;
  }
  EXPECT_EQ(0, UFlatOk_dyn.json_dup);
  EXPECT_EQ(0, UFlatOkR_dyn.json_dup);
  EXPECT_FALSE(recode(&UFlatOk_dyn, "{\"k\":1}", &err).empty()) << err.message;
}

/* A repeated key reached through a flatten cycle marks every node in
 * the cycle, whichever of them the generator reads first. Cap'n Proto
 * 1.4.0 rejects each with "cyclic JSON flattening detected". */
TEST(JsonAnn, RepeatedKeyBitIgnoresTheOrder) {
  const struct capn_dyn_struct *rejects[] = {
      &Rev2A_dyn, &Rev2Parent_dyn, &Rev2Cycle_dyn,
      &Rev2AR_dyn, &Rev2ParentR_dyn, &Rev2CycleR_dyn,
      &Rev7A_dyn, &Rev7B_dyn, &Rev7C_dyn,
      &Rev7AR_dyn, &Rev7BR_dyn, &Rev7CR_dyn,
  };
  for (const struct capn_dyn_struct *s : rejects) {
    EXPECT_EQ(1, s->json_dup) << s->name;
    expect_repeated(s, "{}");
  }
}

/* Wide2 through Wide63 flatten one child. The child is set and empty.
 * Spaced traversal_used is 16, the charge the base encoder records.
 * The document is {}. decode_err is 0. Compact records the same 16. */
TEST(JsonAnn, WideEmptyFlattenedChildMatchesDevelop) {
  const struct capn_dyn_struct *rows[] = {
      &Wide2_dyn,  &Wide3_dyn,  &Wide4_dyn,  &Wide5_dyn,  &Wide6_dyn,
      &Wide7_dyn,  &Wide8_dyn,  &Wide9_dyn,  &Wide10_dyn, &Wide11_dyn,
      &Wide12_dyn, &Wide13_dyn, &Wide14_dyn, &Wide15_dyn, &Wide16_dyn,
      &Wide17_dyn, &Wide18_dyn, &Wide19_dyn, &Wide20_dyn, &Wide21_dyn,
      &Wide22_dyn, &Wide23_dyn, &Wide24_dyn, &Wide25_dyn, &Wide26_dyn,
      &Wide27_dyn, &Wide28_dyn, &Wide29_dyn, &Wide30_dyn, &Wide31_dyn,
      &Wide32_dyn, &Wide33_dyn, &Wide34_dyn, &Wide35_dyn, &Wide36_dyn,
      &Wide37_dyn, &Wide38_dyn, &Wide39_dyn, &Wide40_dyn, &Wide41_dyn,
      &Wide42_dyn, &Wide43_dyn, &Wide44_dyn, &Wide45_dyn, &Wide46_dyn,
      &Wide47_dyn, &Wide48_dyn, &Wide49_dyn, &Wide50_dyn, &Wide51_dyn,
      &Wide52_dyn, &Wide53_dyn, &Wide54_dyn, &Wide55_dyn, &Wide56_dyn,
      &Wide57_dyn, &Wide58_dyn, &Wide59_dyn, &Wide60_dyn, &Wide61_dyn,
      &Wide62_dyn, &Wide63_dyn,
  };
  size_t i;

  for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
    const struct capn_dyn_struct *s = rows[i];
    const struct capn_dyn_field *f = &s->fields[0];
    struct capn c;
    capn_ptr root, child;
    char *out;
    int flags;

    ASSERT_EQ(1, s->nfields) << s->name;
    ASSERT_EQ(CAPN_DYN_STRUCT, f->type.kind) << s->name;
    ASSERT_EQ(1, f->json_flatten) << s->name;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, (int)s->data_words * 8, s->pointers);
    child = capn_new_struct(root.seg, (int)f->type.st->data_words * 8,
                            f->type.st->pointers);
    ASSERT_EQ(0, capn_setp(root, (int)f->offset, child)) << s->name;
    for (flags = 0; flags < 2; flags++) {
      c.decode_err = 0;
      c.traversal_used = 0;
      out = capn_dyn_to_json(s, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
      ASSERT_NE(nullptr, out) << s->name << " " << flags;
      EXPECT_STREQ("{}", out) << s->name << " " << flags;
      EXPECT_EQ(0, c.decode_err) << s->name << " " << flags;
      EXPECT_EQ(16u, c.traversal_used) << s->name << " " << flags;
      free(out);
    }
    capn_free(&c);
  }
}

/* A flattened child in a flatten cycle, or one that reaches such a
 * cycle, drops the document. Repeated keys do not stay. decode_err
 * is 1. Cap'n Proto 1.4.0 throws on these shapes. outer-shared covers
 * TaintIn and TaintInR: a parent scalar k flattens into a cycle that
 * repeats k. outer-mid-shared covers TaintReach and TaintReachR:
 * outer k flattens into Mid(k), and Mid flattens into A <-> B.
 * Mid stays off that cycle. */
TEST(JsonAnn, KeysBehindAFlattenCycleDropTheDocument) {
  struct row {
    const struct capn_dyn_struct *s;
    const char *child;
  };
  const struct row rows[] = {
      {&TaintIn_dyn, "c"}, {&TaintInR_dyn, "c"},
      {&TaintReach_dyn, "x"}, {&TaintReachR_dyn, "x"},
  };

  for (const struct row &r : rows) {
    const struct capn_dyn_field *k = field_of(r.s, "k");
    const struct capn_dyn_field *f = field_of(r.s, r.child);
    struct capn c;
    capn_ptr st, kid;
    char *out;

    EXPECT_EQ(0, r.s->json_dup) << r.s->name;
    ASSERT_NE(nullptr, f);
    capn_init_malloc(&c);
    st = capn_new_struct(capn_root(&c).seg, r.s->data_words * 8, r.s->pointers);
    kid = capn_new_struct(capn_root(&c).seg, f->type.st->data_words * 8, f->type.st->pointers);
    ASSERT_EQ(0, capn_dyn_set_bits(st, k, 1));
    ASSERT_EQ(0, capn_dyn_set_bits(kid, field_of(f->type.st, "k"), 2));
    ASSERT_EQ(0, capn_setp(st, (int) f->offset, kid));
    c.decode_err = 0;
    out = capn_dyn_to_json(r.s, st, CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, out) << r.s->name;
    EXPECT_EQ(1, c.decode_err) << r.s->name;
    free(out);
    c.decode_err = 0;
    out = capn_dyn_to_json(r.s, st, 0);
    EXPECT_EQ(nullptr, out) << r.s->name;
    EXPECT_EQ(1, c.decode_err) << r.s->name;
    free(out);
    capn_free(&c);
  }
}

/* A pointer that returns to a struct already on the path drops the
 * document. The schema cycle stops both walks before the nested
 * body. CycleA charges 32. TaintReachA charges 16. TaintIn charges
 * 32. decode_err is 1. */
TEST(JsonAnn, GeneratedWireCyclesDropTheDocument) {
  struct capn c;
  capn_ptr a, b, in, loop, back;
  char *out;
  int flags;

  capn_init_malloc(&c);
  a = capn_new_struct(capn_root(&c).seg, CycleA_dyn.data_words * 8, CycleA_dyn.pointers);
  b = capn_new_struct(capn_root(&c).seg, CycleB_dyn.data_words * 8, CycleB_dyn.pointers);
  ASSERT_EQ(0, capn_setp(a, (int) field_of(&CycleA_dyn, "fwd")->offset, b));
  ASSERT_EQ(0, capn_setp(b, (int) field_of(&CycleB_dyn, "back")->offset, a));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(&CycleA_dyn, a, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_EQ(32u, c.traversal_used) << flags;
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  a = capn_new_struct(capn_root(&c).seg, TaintReachA_dyn.data_words * 8, TaintReachA_dyn.pointers);
  b = capn_new_struct(capn_root(&c).seg, TaintReachB_dyn.data_words * 8, TaintReachB_dyn.pointers);
  ASSERT_EQ(0, capn_setp(a, (int) field_of(&TaintReachA_dyn, "b")->offset, b));
  ASSERT_EQ(0, capn_setp(b, (int) field_of(&TaintReachB_dyn, "a")->offset, a));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(&TaintReachA_dyn, a, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_EQ(16u, c.traversal_used) << flags;
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  in = capn_new_struct(capn_root(&c).seg, TaintIn_dyn.data_words * 8, TaintIn_dyn.pointers);
  loop = capn_new_struct(capn_root(&c).seg, TaintInLoop_dyn.data_words * 8, TaintInLoop_dyn.pointers);
  back = capn_new_struct(capn_root(&c).seg, TaintInBack_dyn.data_words * 8, TaintInBack_dyn.pointers);
  ASSERT_EQ(0, capn_dyn_set_bits(in, field_of(&TaintIn_dyn, "k"), 1));
  ASSERT_EQ(0, capn_dyn_set_bits(loop, field_of(&TaintInLoop_dyn, "k"), 2));
  ASSERT_EQ(0, capn_setp(in, (int) field_of(&TaintIn_dyn, "c")->offset, loop));
  ASSERT_EQ(0, capn_setp(loop, (int) field_of(&TaintInLoop_dyn, "back")->offset, back));
  ASSERT_EQ(0, capn_setp(back, (int) field_of(&TaintInBack_dyn, "fwd")->offset, loop));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(&TaintIn_dyn, in, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_EQ(32u, c.traversal_used) << flags;
    free(out);
  }
  capn_free(&c);
}

/* TaintReachA and TaintReachAR set the pointer b to an empty struct.
 * The flatten bit is 1 and the type cycle reaches the parent, so
 * both forms return no document and decode_err is 1. TaintReachB
 * and TaintReachBR use the key a and the same result.
 * Cap'n Proto 1.4.0 rejects these schemas while it loads them. */
TEST(JsonAnn, TaintReachSet0Matches140) {
  struct row {
    const struct capn_dyn_struct *s;
    const char *key;
  };
  const struct row rows[] = {
      {&TaintReachA_dyn, "b"},
      {&TaintReachAR_dyn, "b"},
      {&TaintReachB_dyn, "a"},
      {&TaintReachBR_dyn, "a"},
  };

  for (const struct row &r : rows) {
    const struct capn_dyn_field *f = field_of(r.s, r.key);
    struct capn c;
    capn_ptr st, kid;
    char *out;
    int flags;

    ASSERT_NE(nullptr, f) << r.s->name;
    EXPECT_EQ(1, f->json_flatten) << r.s->name;
    capn_init_malloc(&c);
    st = capn_new_struct(capn_root(&c).seg, r.s->data_words * 8, r.s->pointers);
    kid = capn_new_struct(st.seg, f->type.st->data_words * 8, f->type.st->pointers);
    ASSERT_EQ(0, capn_setp(st, (int)f->offset, kid));
    for (flags = 0; flags < 2; flags++) {
      c.decode_err = 0;
      c.traversal_used = 0;
      out = capn_dyn_to_json(r.s, st, flags == 0 ? CAPN_DYN_COMPACT : 0);
      EXPECT_EQ(nullptr, out) << r.s->name << flags;
      EXPECT_EQ(1, c.decode_err) << r.s->name << flags;
      EXPECT_EQ(16u, c.traversal_used) << r.s->name << flags;
      free(out);
    }
    capn_free(&c);
  }
}

/* A set empty child drops the document and decode_err is 1.
 * {} still decodes, and the child pointer stays unset. Encoding
 * that unset child writes {}. Cap'n Proto 1.4.0 rejects the schema
 * while it loads it. */
TEST(JsonAnn, TaintReachSet0RoundTrips) {
  const struct capn_dyn_struct *rows[] = {
      &TaintReachA_dyn, &TaintReachAR_dyn, &TaintReachB_dyn, &TaintReachBR_dyn};
  const char *keys[] = {"b", "b", "a", "a"};
  int i;

  for (i = 0; i < 4; i++) {
    const struct capn_dyn_field *f = field_of(rows[i], keys[i]);
    struct capn src, dst;
    struct capn_dyn_error err;
    capn_ptr st, kid, back, got;
    char *out, *again;

    ASSERT_NE(nullptr, f);
    EXPECT_EQ(1, f->json_flatten);
    capn_init_malloc(&src);
    st = capn_new_struct(capn_root(&src).seg, rows[i]->data_words * 8,
                         rows[i]->pointers);
    kid = capn_new_struct(st.seg, f->type.st->data_words * 8, f->type.st->pointers);
    ASSERT_EQ(0, capn_setp(st, (int)f->offset, kid));
    src.decode_err = 0;
    out = capn_dyn_to_json(rows[i], st, CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, out);
    EXPECT_EQ(1, src.decode_err);
    free(out);
    capn_init_malloc(&dst);
    memset(&err, 0, sizeof err);
    ASSERT_EQ(0, capn_dyn_from_json(rows[i], "{}", 2, capn_root(&dst).seg,
                                    &back, &err))
        << err.message;
    got = capn_getp(back, (int)f->offset, 1);
    EXPECT_EQ(CAPN_NULL, got.type);
    again = capn_dyn_to_json(rows[i], back, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, again);
    EXPECT_STREQ("{}", again);
    free(again);
    capn_free(&dst);
    capn_free(&src);
  }
}

/* A set child whose type reaches a type already on the flatten
 * path drops the document. decode_err is 1. Cap'n Proto 1.4.0
 * rejects these schemas while it loads them. */
TEST(JsonAnn, TaintCycleRowsMatch140) {
  struct row {
    const struct capn_dyn_struct *s;
    int index;
    size_t used;
  };
  const struct row rows[] = {
      {&CycleA_dyn, 0, 32},
      {&CycleB_dyn, 0, 32},
      {&TaintIn_dyn, 1, 32},
      {&TaintInR_dyn, 1, 32},
      {&TaintInBack_dyn, 0, 32},
      {&TaintInBackR_dyn, 0, 32},
      {&TaintInLoop_dyn, 1, 16},
      {&TaintInLoopR_dyn, 1, 16},
      {&TaintReach_dyn, 1, 32},
      {&TaintReachR_dyn, 1, 32},
      {&TaintReachMid_dyn, 1, 16},
      {&TaintReachMidR_dyn, 1, 16},
  };

  for (const struct row &r : rows) {
    const struct capn_dyn_field *f = &r.s->fields[r.index];
    struct capn c;
    capn_ptr st, kid;
    char *out;

    ASSERT_EQ(CAPN_DYN_STRUCT, f->type.kind) << r.s->name;
    EXPECT_EQ(1, f->json_flatten) << r.s->name;
    capn_init_malloc(&c);
    st = capn_new_struct(capn_root(&c).seg, r.s->data_words * 8, r.s->pointers);
    kid = capn_new_struct(st.seg, f->type.st->data_words * 8, f->type.st->pointers);
    ASSERT_EQ(0, capn_setp(st, (int)f->offset, kid));
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(r.s, st, CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, out) << r.s->name;
    EXPECT_EQ(1, c.decode_err) << r.s->name;
    EXPECT_EQ(r.used, c.traversal_used) << r.s->name;
    free(out);
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(r.s, st, 0);
    EXPECT_EQ(nullptr, out) << r.s->name;
    EXPECT_EQ(1, c.decode_err) << r.s->name;
    EXPECT_EQ(r.used, c.traversal_used) << r.s->name;
    free(out);
    capn_free(&c);
  }
}

/* Hold(T) flattens its parameter. Bound to a struct whose two names
 * are empty, encode and decode give the base output. */
TEST(JsonAnn, FlattenedGenericParameterKeepsBase) {
  const struct capn_dyn_struct *roots[] = {&UseFlat_dyn, &UseFlatR_dyn};
  struct capn_dyn_error err;

  EXPECT_EQ(1, UseFlatDup_dyn.json_dup);
  EXPECT_EQ(nullptr, field_of(&UseFlatDup_dyn, "a")->json_name);
  for (const struct capn_dyn_struct *s : roots) {
    EXPECT_EQ(0, s->json_dup) << s->name;
    EXPECT_EQ("{\"h\":{}}", recode(s, "{\"h\":{\"\":1}}", &err)) << err.message;
    EXPECT_EQ("{\"h\":{\"a\":1,\"b\":2}}", recode(s, "{\"h\":{\"a\":1,\"b\":2}}", &err))
        << err.message;
    EXPECT_EQ("{}", recode(s, "{}", &err)) << err.message;
  }
}

/* -INT_MIN has no int value, so that count is malformed. Encode and
 * decode fail and nothing negates it. */
TEST(JsonAnn, EnumCountOfIntMinIsAnError) {
  static const char *names[] = {"red", "blue", nullptr};
  struct capn_dyn_enum hue = {"Hue", 0x111ull, INT_MIN, names, nullptr};
  struct capn_dyn_field field;
  struct capn_dyn_struct box;
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;

  memset(&field, 0, sizeof field);
  memset(&box, 0, sizeof box);
  field.name = "hue";
  field.type.kind = CAPN_DYN_ENUM;
  field.type.en = &hue;
  field.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  box.name = "Box";
  box.id = 0x222ull;
  box.data_words = 1;
  box.nfields = 1;
  box.fields = &field;

  capn_init_malloc(&c);
  memset(&err, 0, sizeof err);
  EXPECT_NE(0, capn_dyn_from_json(&box, "{\"hue\":\"red\"}", strlen("{\"hue\":\"red\"}"),
                                 capn_root(&c).seg, &st, &err));
  memset(&err, 0, sizeof err);
  EXPECT_NE(0, capn_dyn_from_json(&box, "{\"hue\":1}", strlen("{\"hue\":1}"),
                                 capn_root(&c).seg, &st, &err));
  memset(&err, 0, sizeof err);
  EXPECT_NE(0, capn_dyn_from_text(&box, "(hue = red)", strlen("(hue = red)"),
                                 capn_root(&c).seg, &st, &err));
  st = capn_new_struct(capn_root(&c).seg, box.data_words * 8, box.pointers);
  ASSERT_NE(CAPN_NULL, st.type);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = capn_dyn_to_json(&box, st, 0);
  EXPECT_EQ(nullptr, out);
  free(out);
  out = capn_dyn_to_text(&box, st);
  EXPECT_EQ(nullptr, out);
  free(out);
  capn_free(&c);
}

static void zfield(struct capn_dyn_field *f, const char *name, uint8_t kind) {
  memset(f, 0, sizeof *f);
  f->name = name;
  f->type.kind = kind;
  f->discriminant = CAPN_DYN_NO_DISCRIMINANT;
}

static void zstruct(struct capn_dyn_struct *s, const char *name, uint16_t ptrs,
                    struct capn_dyn_field *fields, int nfields) {
  memset(s, 0, sizeof *s);
  s->name = name;
  s->pointers = ptrs;
  s->fields = fields;
  s->nfields = nfields;
}

/* Builder chains encode in full.
 * A pointer read back from the wire uses the reader budget.
 * Depth 64 keeps a text or data leaf.
 * A list chain of 33 structs makes 1.4.0 throw.
 * That read returns no document and decode_err is 1.
 * Lengths match JsonCodec in C++ 1.4.0. */
TEST(JsonAnn, ReaderBudgetMatches140) {
  struct capn_dyn_field bf;
  struct capn_dyn_field tf[2];
  struct capn_dyn_field lf;
  struct capn_dyn_field df[2];
  struct capn_dyn_struct box, text, listb, data;
  struct capn_dyn_type elem, u8;
  struct capn c;
  capn_ptr root, cur, st, blob;
  char *out;
  int i;

  zfield(&bf, "p", CAPN_DYN_STRUCT);
  zstruct(&box, "Box", 1, &bf, 1);
  bf.type.st = &box;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 1; i < 64; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(380u, strlen(out));
  free(out);
  out = capn_dyn_to_json(&box, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(443u, strlen(out));
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 1; i < 2000; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(386u, strlen(out));
  free(out);
  out = capn_dyn_to_json(&box, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(450u, strlen(out));
  free(out);
  capn_free(&c);

  zfield(&tf[0], "p", CAPN_DYN_STRUCT);
  zfield(&tf[1], "t", CAPN_DYN_TEXT);
  tf[1].offset = 1;
  zstruct(&text, "BoxT", 2, tf, 2);
  tf[0].type.st = &text;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  cur = root;
  for (i = 1; i < 64; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 2);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  {
    capn_text tx;
    tx.str = "a";
    tx.len = 1;
    tx.seg = NULL;
    ASSERT_EQ(0, capn_set_text(cur, 1, tx));
  }
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&text, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(380u, strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&text, st, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(443u, strlen(out));
  free(out);
  capn_free(&c);

  zfield(&lf, "xs", CAPN_DYN_LIST);
  zstruct(&listb, "ListBox", 1, &lf, 1);
  memset(&elem, 0, sizeof elem);
  elem.kind = CAPN_DYN_STRUCT;
  elem.st = &listb;
  lf.type.elem = &elem;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 1; i < 33; i++) {
    capn_ptr lst = capn_new_struct_list(cur.seg, 1, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, lst));
    cur = capn_getp(lst, 0, 0);
  }
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&listb, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(288u, strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&listb, st, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(320u, strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  memset(&u8, 0, sizeof u8);
  u8.kind = CAPN_DYN_UINT8;
  zfield(&df[0], "b", CAPN_DYN_LIST);
  df[0].type.elem = &u8;
  zfield(&df[1], "p", CAPN_DYN_STRUCT);
  df[1].offset = 1;
  zstruct(&data, "BoxB", 2, df, 2);
  df[1].type.st = &data;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  cur = root;
  for (i = 1; i < 64; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 2);
    ASSERT_EQ(0, capn_setp(cur, 1, nxt));
    cur = nxt;
  }
  blob = capn_new_list(cur.seg, 1, 1, 0);
  ASSERT_NE(CAPN_NULL, blob.type);
  blob.data[0] = 1;
  ASSERT_EQ(0, capn_setp(cur, 0, blob));
  c.decode_err = 0;
  out = capn_dyn_to_json(&data, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&data, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(380u, strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&data, st, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(443u, strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Each object fills its segment.
 * A later pointer has nowhere to put a landing tag. */
static struct capn_segment *tight_seg(void *, uint32_t, int sz) {
  struct capn_segment *s;
  sz += (int)sizeof(struct capn_segment);
  s = (struct capn_segment *)calloc(1, (size_t)sz);
  if (s == NULL)
    return NULL;
  s->data = (char *)(s + 1);
  s->cap = (size_t)sz - sizeof(*s);
  s->user = s;
  return s;
}

static void expect_tail(const char *out, const char *inner, int closes) {
  int n = (int)strlen(out);
  int m = (int)strlen(inner);
  int i;
  ASSERT_GE(n, m + closes);
  EXPECT_EQ(0, memcmp(out + n - m - closes, inner, (size_t)m));
  for (i = 0; i < closes; i++)
    EXPECT_EQ('}', out[n - closes + i]);
}

/* The payload sits in a full second segment.
 * The element pointer is a double-far.
 * The chain and the list stay in the first segment. */
static void expect_double_far_leaf(uint8_t elem_kind, int nbytes, int zero,
                                   const char *bytes, int want_len,
                                   const char *inner) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct box;
  struct capn_dyn_type el;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root, cur, list, blob, st;
  char *out;
  int i;

  zfield(&f[0], "p", CAPN_DYN_STRUCT);
  zfield(&f[1], "xs", CAPN_DYN_LIST);
  f[1].offset = 1;
  memset(&el, 0, sizeof el);
  el.kind = elem_kind;
  f[1].type.elem = &el;
  zstruct(&box, "BoxL", 2, f, 2);
  f[0].type.st = &box;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  cur = root;
  for (i = 1; i < 63; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 2);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  seg = tight_seg(NULL, 0, 8);
  ASSERT_NE(nullptr, seg);
  seg->len = seg->cap;
  if (!zero && bytes != NULL && nbytes > 0)
    memcpy(seg->data, bytes, (size_t)nbytes);
  capn_append_segment(&c, seg);
  memset(&blob, 0, sizeof blob);
  blob.type = CAPN_LIST;
  blob.datasz = 1;
  blob.len = zero ? 0 : nbytes;
  blob.data = seg->data;
  blob.seg = seg;
  list = capn_new_ptr_list(cur.seg, 1);
  ASSERT_EQ(0, capn_setp(list, 0, blob));
  ASSERT_EQ(6, (int)((unsigned char)list.data[0] & 7));
  ASSERT_EQ(0, capn_setp(cur, 1, list));
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(want_len, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  expect_tail(out, inner, 62);
  free(out);
  capn_free(&c);
}

/* Wire read of a chain.
 * depth is the struct count.
 * The leaf list sits on pointer 1.
 * A chain past the nesting limit keeps the closed prefix.
 * want_err is decode_err on that prefix.
 * closes below zero means depth minus one. */
static void expect_list_leaf(int depth, uint8_t elem_kind, capn_ptr list,
                             int want_len, const char *inner,
                             const struct capn_dyn_struct *est = NULL,
                             int want_err = 0, int closes = -1) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct box;
  struct capn_dyn_type el;
  struct capn c;
  capn_ptr root, cur, st;
  char *out;
  int i;

  zfield(&f[0], "p", CAPN_DYN_STRUCT);
  zfield(&f[1], "xs", CAPN_DYN_LIST);
  f[1].offset = 1;
  memset(&el, 0, sizeof el);
  el.kind = elem_kind;
  el.st = est;
  f[1].type.elem = &el;
  zstruct(&box, "BoxL", 2, f, 2);
  f[0].type.st = &box;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  cur = root;
  for (i = 1; i < depth; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 2);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  ASSERT_EQ(0, capn_setp(cur, 1, list));
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out) << depth;
  EXPECT_EQ(want_len, (int)strlen(out)) << depth;
  EXPECT_EQ(want_err, c.decode_err) << depth;
  expect_tail(out, inner, closes < 0 ? depth - 1 : closes);
  free(out);
  capn_free(&c);
}

TEST(JsonAnn, FlattenPrefixMatchesBase) {
  struct capn_dyn_field innerf, outerf;
  struct capn_dyn_struct inner, outer;
  int lens[] = {255, 256, 257, 300, 511, 512, 513};
  int i;

  zfield(&innerf, "k", CAPN_DYN_UINT32);
  zstruct(&inner, "Inner", 0, &innerf, 1);
  inner.data_words = 1;
  zfield(&outerf, "inner", CAPN_DYN_STRUCT);
  outerf.type.st = &inner;
  outerf.json_flatten = 1;
  zstruct(&outer, "Outer", 1, &outerf, 1);

  for (i = 0; i < 7; i++) {
    int n = lens[i];
    struct capn c;
    capn_ptr root, kid;
    char *pre = (char *)malloc((size_t)n + 1);
    char *out;
    int compact = n + 7;
    int pretty = n + 8;
    ASSERT_NE(nullptr, pre);
    memset(pre, 'p', (size_t)n);
    pre[n] = 0;
    outerf.json_prefix = pre;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 1);
    kid = capn_new_struct(root.seg, 8, 0);
    capn_write32(kid, 0, 9);
    ASSERT_EQ(0, capn_setp(root, 0, kid));
    out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << n;
    EXPECT_EQ(compact, (int)strlen(out)) << n;
    EXPECT_EQ('{', out[0]);
    EXPECT_EQ('"', out[1]);
    EXPECT_EQ('k', out[2 + n]);
    EXPECT_EQ(0, memcmp(out + 2, pre, (size_t)n));
    free(out);
    out = capn_dyn_to_json(&outer, root, 0);
    ASSERT_NE(nullptr, out) << n;
    EXPECT_EQ(pretty, (int)strlen(out)) << n;
    free(out);
    capn_free(&c);
    free(pre);
  }
}

/* A non-empty outer flatten prefix joins the inner prefix.
 * Each join allocates the combined key.
 * Bytes match JsonCodec handleByAnnotation in C++ 1.4.0. */
TEST(JsonAnn, NestedFlattenPrefixJoins) {
  struct capn_dyn_field leafk, midf, topf;
  struct capn_dyn_struct leaf, mid, top;
  const char *shorts[] = {"aa", "bb", "{\"aabbk\":9}", "{\"aabbk\": 9}"};
  char *longa, *longb, *compact, *pretty;
  struct capn c;
  capn_ptr root, midp, leafp;
  char *out;

  zfield(&leafk, "k", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &leafk, 1);
  leaf.data_words = 1;
  zfield(&midf, "leaf", CAPN_DYN_STRUCT);
  midf.type.st = &leaf;
  midf.json_flatten = 1;
  zstruct(&mid, "Mid", 1, &midf, 1);
  zfield(&topf, "mid", CAPN_DYN_STRUCT);
  topf.type.st = &mid;
  topf.json_flatten = 1;
  zstruct(&top, "Top", 1, &topf, 1);

  topf.json_prefix = shorts[0];
  midf.json_prefix = shorts[1];
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  midp = capn_new_struct(root.seg, 0, 1);
  leafp = capn_new_struct(root.seg, 8, 0);
  capn_write32(leafp, 0, 9);
  ASSERT_EQ(0, capn_setp(midp, 0, leafp));
  ASSERT_EQ(0, capn_setp(root, 0, midp));
  out = capn_dyn_to_json(&top, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(shorts[2], out);
  free(out);
  out = capn_dyn_to_json(&top, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(shorts[3], out);
  free(out);
  capn_free(&c);

  longa = (char *)malloc(301);
  longb = (char *)malloc(213);
  compact = (char *)malloc(520);
  pretty = (char *)malloc(521);
  ASSERT_NE(nullptr, longa);
  ASSERT_NE(nullptr, longb);
  ASSERT_NE(nullptr, compact);
  ASSERT_NE(nullptr, pretty);
  memset(longa, 'a', 300);
  longa[300] = 0;
  memset(longb, 'b', 212);
  longb[212] = 0;
  compact[0] = '{';
  compact[1] = '"';
  memcpy(compact + 2, longa, 300);
  memcpy(compact + 302, longb, 212);
  memcpy(compact + 514, "k\":9}", 5);
  compact[519] = 0;
  pretty[0] = '{';
  pretty[1] = '"';
  memcpy(pretty + 2, longa, 300);
  memcpy(pretty + 302, longb, 212);
  memcpy(pretty + 514, "k\": 9}", 6);
  pretty[520] = 0;
  topf.json_prefix = longa;
  midf.json_prefix = longb;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  midp = capn_new_struct(root.seg, 0, 1);
  leafp = capn_new_struct(root.seg, 8, 0);
  capn_write32(leafp, 0, 9);
  ASSERT_EQ(0, capn_setp(midp, 0, leafp));
  ASSERT_EQ(0, capn_setp(root, 0, midp));
  out = capn_dyn_to_json(&top, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(compact, out);
  EXPECT_EQ(519, (int)strlen(out));
  free(out);
  out = capn_dyn_to_json(&top, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(pretty, out);
  EXPECT_EQ(520, (int)strlen(out));
  free(out);
  capn_free(&c);
  free(longa);
  free(longb);
  free(compact);
  free(pretty);
}

TEST(JsonAnn, ListLeafAtReaderDepth63) {
  struct capn c;
  capn_ptr list, blob;
  capn_text tx;

  capn_init_malloc(&c);
  list = capn_new_ptr_list(capn_root(&c).seg, 1);
  tx.str = "a";
  tx.len = 1;
  tx.seg = NULL;
  ASSERT_EQ(0, capn_set_text(list, 0, tx));
  expect_list_leaf(63, CAPN_DYN_TEXT, list, 383, "{\"xs\":[\"\"]}", NULL, 1);
  expect_list_leaf(62, CAPN_DYN_TEXT, list, 378, "{\"xs\":[\"a\"]}");
  expect_list_leaf(64, CAPN_DYN_TEXT, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
  capn_free(&c);

  capn_init_malloc(&c);
  list = capn_new_ptr_list(capn_root(&c).seg, 2);
  tx.str = "a";
  tx.len = 1;
  tx.seg = NULL;
  ASSERT_EQ(0, capn_set_text(list, 0, tx));
  tx.str = "bb";
  tx.len = 2;
  ASSERT_EQ(0, capn_set_text(list, 1, tx));
  expect_list_leaf(63, CAPN_DYN_TEXT, list, 386, "{\"xs\":[\"\",\"\"]}", NULL, 1);
  capn_free(&c);

  capn_init_malloc(&c);
  list = capn_new_ptr_list(capn_root(&c).seg, 1);
  tx.str = "";
  tx.len = 0;
  tx.seg = NULL;
  ASSERT_EQ(0, capn_set_text(list, 0, tx));
  expect_list_leaf(63, CAPN_DYN_TEXT, list, 383, "{\"xs\":[\"\"]}", NULL, 1);
  capn_free(&c);

  capn_init_malloc(&c);
  list = capn_new_ptr_list(capn_root(&c).seg, 0);
  expect_list_leaf(63, CAPN_DYN_TEXT, list, 381, "{\"xs\":[]}");
  capn_free(&c);

  capn_init_malloc(&c);
  list = capn_new_ptr_list(capn_root(&c).seg, 1);
  blob = capn_new_list(list.seg, 1, 1, 0);
  ASSERT_NE(CAPN_NULL, blob.type);
  blob.data[0] = 1;
  ASSERT_EQ(0, capn_setp(list, 0, blob));
  expect_list_leaf(63, CAPN_DYN_DATA, list, 383, "{\"xs\":[[]]}", NULL, 1);
  expect_list_leaf(64, CAPN_DYN_DATA, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
  capn_free(&c);

  capn_init_malloc(&c);
  list = capn_new_ptr_list(capn_root(&c).seg, 1);
  blob = capn_new_list(list.seg, 0, 1, 0);
  ASSERT_EQ(0, capn_setp(list, 0, blob));
  expect_list_leaf(63, CAPN_DYN_DATA, list, 383, "{\"xs\":[[]]}", NULL, 1);
  capn_free(&c);

  expect_double_far_leaf(CAPN_DYN_TEXT, 2, 0, "a", 383, "{\"xs\":[\"\"]}");
  expect_double_far_leaf(CAPN_DYN_TEXT, 1, 0, "", 383, "{\"xs\":[\"\"]}");
  expect_double_far_leaf(CAPN_DYN_DATA, 0, 1, NULL, 383, "{\"xs\":[[]]}");
}

/* Depth 60 through 66 for each element kind.
 * Text, data, int32, bool, and uint8 encode through depth 61.
 * Depth 62 and 63 shorten the leaf.
 * Depth 64 and beyond keep a 380-byte prefix and decode_err is 1. */
TEST(JsonAnn, LeafDepth60To66) {
  struct capn_dyn_field xf;
  struct capn_dyn_struct inner;
  int d;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&inner, "Inner", 0, &xf, 1);
  inner.data_words = 1;

  for (d = 60; d <= 66; d++) {
    struct capn c;
    capn_ptr list, el, blob;
    capn_text tx;
    capn_list32 nums;
    capn_list1 bits;
    int text_len = 6 * (d + 1);

    capn_init_malloc(&c);
    list = capn_new_struct_list(capn_root(&c).seg, 1, 0, 1);
    el = capn_getp(list, 0, 0);
    tx.str = "a";
    tx.len = 1;
    tx.seg = NULL;
    ASSERT_EQ(0, capn_set_text(el, 0, tx)) << d;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_TEXT, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else if (d >= 62)
      expect_list_leaf(d, CAPN_DYN_TEXT, list, d == 62 ? 377 : 383,
                       "{\"xs\":[\"\"]}", NULL, d == 62 ? 1 : 0);
    else
      expect_list_leaf(d, CAPN_DYN_TEXT, list, text_len, "{\"xs\":[\"a\"]}");
    capn_free(&c);

    capn_init_malloc(&c);
    list = capn_new_struct_list(capn_root(&c).seg, 1, 0, 1);
    el = capn_getp(list, 0, 0);
    tx.str = "";
    tx.len = 0;
    tx.seg = NULL;
    ASSERT_EQ(0, capn_set_text(el, 0, tx)) << d;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_TEXT, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else
      expect_list_leaf(d, CAPN_DYN_TEXT, list, text_len - 1, "{\"xs\":[\"\"]}",
                       NULL, d == 62 ? 1 : 0);
    capn_free(&c);

    capn_init_malloc(&c);
    list = capn_new_struct_list(capn_root(&c).seg, 1, 0, 1);
    el = capn_getp(list, 0, 0);
    blob = capn_new_list(el.seg, 1, 1, 0);
    ASSERT_NE(CAPN_NULL, blob.type) << d;
    blob.data[0] = 1;
    ASSERT_EQ(0, capn_setp(el, 0, blob)) << d;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_DATA, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else if (d >= 62)
      expect_list_leaf(d, CAPN_DYN_DATA, list, d == 62 ? 377 : 383,
                       "{\"xs\":[[]]}", NULL, d == 62 ? 1 : 0);
    else
      expect_list_leaf(d, CAPN_DYN_DATA, list, text_len, "{\"xs\":[[1]]}");
    capn_free(&c);

    capn_init_malloc(&c);
    list = capn_new_struct_list(capn_root(&c).seg, 1, 8, 0);
    el = capn_getp(list, 0, 0);
    capn_write32(el, 0, 4);
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_STRUCT, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", &inner, 1, 60);
    else if (d == 63)
      expect_list_leaf(d, CAPN_DYN_STRUCT, list, 381, "{\"xs\":[]}",
                       &inner, 1, -1);
    else
      expect_list_leaf(d, CAPN_DYN_STRUCT, list, text_len + 4, "{\"xs\":[{\"x\":4}]}",
                       &inner);
    capn_free(&c);

    capn_init_malloc(&c);
    nums = capn_new_list32(capn_root(&c).seg, 1);
    ASSERT_EQ(0, capn_set32(nums, 0, 9)) << d;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_INT32, nums.p, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else
      expect_list_leaf(d, CAPN_DYN_INT32, nums.p, text_len - 2, "{\"xs\":[9]}");
    capn_free(&c);

    capn_init_malloc(&c);
    bits = capn_new_list1(capn_root(&c).seg, 1);
    ASSERT_EQ(0, capn_set1(bits, 0, 1)) << d;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_BOOL, bits.p, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else
      expect_list_leaf(d, CAPN_DYN_BOOL, bits.p, text_len + 1, "{\"xs\":[true]}");
    capn_free(&c);

    capn_init_malloc(&c);
    blob = capn_new_list(capn_root(&c).seg, 1, 1, 0);
    ASSERT_NE(CAPN_NULL, blob.type) << d;
    blob.data[0] = 7;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_UINT8, blob, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else
      expect_list_leaf(d, CAPN_DYN_UINT8, blob, text_len - 2, "{\"xs\":[7]}");
    capn_free(&c);

    capn_init_malloc(&c);
    list = capn_new_ptr_list(capn_root(&c).seg, 1);
    tx.str = "a";
    tx.len = 1;
    tx.seg = NULL;
    ASSERT_EQ(0, capn_set_text(list, 0, tx)) << d;
    if (d >= 64)
      expect_list_leaf(d, CAPN_DYN_TEXT, list, 380, "{\"p\":{\"p\":{\"p\":{}}}}", NULL, 1, 60);
    else if (d == 63)
      expect_list_leaf(d, CAPN_DYN_TEXT, list, 383, "{\"xs\":[\"\"]}", NULL, 1);
    else
      expect_list_leaf(d, CAPN_DYN_TEXT, list, text_len, "{\"xs\":[\"a\"]}");
    capn_free(&c);
  }
}

/* A data leaf at struct depth 64.
 * The wire read writes 380 bytes and decode_err is 1.
 * One struct past that depth keeps the same prefix. */
TEST(JsonAnn, DataLeafAtReaderDepth64) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct box;
  struct capn c;
  capn_ptr root, cur, blob, st;
  char *out;
  int i;

  zfield(&f[0], "d", CAPN_DYN_DATA);
  zfield(&f[1], "p", CAPN_DYN_STRUCT);
  f[1].offset = 1;
  zstruct(&box, "BoxD", 2, f, 2);
  f[1].type.st = &box;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  cur = root;
  for (i = 1; i < 64; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 2);
    ASSERT_EQ(0, capn_setp(cur, 1, nxt));
    cur = nxt;
  }
  blob = capn_new_list(cur.seg, 1, 1, 0);
  ASSERT_NE(CAPN_NULL, blob.type);
  blob.data[0] = 1;
  ASSERT_EQ(0, capn_setp(cur, 0, blob));
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(380, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  expect_tail(out, "{}", 63);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  cur = root;
  for (i = 1; i < 65; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 2);
    ASSERT_EQ(0, capn_setp(cur, 1, nxt));
    cur = nxt;
  }
  blob = capn_new_list(cur.seg, 1, 1, 0);
  ASSERT_NE(CAPN_NULL, blob.type);
  blob.data[0] = 1;
  ASSERT_EQ(0, capn_setp(cur, 0, blob));
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(380, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  expect_tail(out, "{}", 63);
  free(out);
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(443, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

TEST(JsonAnn, DataKindMatchesBase) {
  struct capn_dyn_field f;
  struct capn_dyn_struct hold;
  struct capn c;
  capn_ptr root, bad, blob, inner;
  char *out;

  zfield(&f, "d", CAPN_DYN_DATA);
  zstruct(&hold, "Hold", 1, &f, 1);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  bad = capn_new_list(root.seg, 2, 4, 0);
  ASSERT_NE(CAPN_NULL, bad.type);
  ASSERT_NE(nullptr, bad.data);
  ((unsigned char *)bad.data)[0] = 68;
  ((unsigned char *)bad.data)[1] = 136;
  ASSERT_EQ(0, capn_setp(root, 0, bad));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"d\":[]}", out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  inner = capn_new_struct(root.seg, 8, 0);
  ASSERT_EQ(0, capn_setp(root, 0, inner));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"d\":[]}", out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  blob = capn_new_list(root.seg, 0, 1, 0);
  ASSERT_EQ(0, capn_setp(root, 0, blob));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"d\":[]}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  blob = capn_new_list(root.seg, 1, 1, 0);
  blob.data[0] = 7;
  ASSERT_EQ(0, capn_setp(root, 0, blob));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"d\":[7]}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A byte count of 9 needs two words.
 * Three words in the segment leave the list body past the end.
 * 1.4.0 raises. The encode returns no document and decode_err is 1.
 * Four words encode the nine bytes, the last of them zero.
 * Wire words are little-endian on every host. */
static void put_le64(char *p, uint64_t v) {
  int i;

  for (i = 0; i < 8; i++)
    p[i] = (char) ((v >> (8 * i)) & 0xff);
}

TEST(JsonAnn, ByteListPastTheWord) {
  struct capn_dyn_field f;
  struct capn_dyn_struct box;
  struct capn c;
  struct capn_segment *seg;
  char *saved;
  char buf[32];
  char *out;
  uint64_t rootp = 1ull << 48;
  uint64_t listp = 1ull | (2ull << 32) | (9ull << 35);

  zfield(&f, "d", CAPN_DYN_DATA);
  zstruct(&box, "Box", 1, &f, 1);
  capn_init_malloc(&c);
  seg = capn_root(&c).seg;
  saved = seg->data;
  memset(buf, 0, sizeof buf);
  put_le64(buf, rootp);
  put_le64(buf + 8, listp);
  buf[16] = 7;
  seg->data = buf;
  seg->cap = sizeof buf;
  seg->len = 24;
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, capn_getp(capn_root(&c), 0, 1), CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  seg->len = 32;
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, capn_getp(capn_root(&c), 0, 1), CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"d\":[7,0,0,0,0,0,0,0,0]}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  seg->data = saved;
  capn_free(&c);
}

/* A wider Data element encodes as an empty list.
 * decode_err is 1.
 * A byte list encodes its bytes and leaves decode_err at 0.
 * A double-far wider list does the same. */
static void expect_data_elem(struct capn *c, capn_ptr elem, const char *compact,
                             const char *pretty, int err) {
  struct capn_dyn_field f;
  struct capn_dyn_struct box;
  struct capn_dyn_type el;
  capn_ptr root, list, st;
  char *out;

  zfield(&f, "xs", CAPN_DYN_LIST);
  memset(&el, 0, sizeof el);
  el.kind = CAPN_DYN_DATA;
  f.type.elem = &el;
  zstruct(&box, "BoxL", 1, &f, 1);

  root = capn_new_struct(capn_root(c).seg, 0, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  list = capn_new_ptr_list(root.seg, 1);
  ASSERT_NE(CAPN_NULL, list.type);
  ASSERT_EQ(0, capn_setp(list, 0, elem));
  ASSERT_EQ(0, capn_setp(root, 0, list));
  ASSERT_EQ(0, capn_set_root(c, root));
  c->decode_err = 0;
  st = capn_getp(capn_root(c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(compact, out);
  EXPECT_EQ(err, c->decode_err);
  free(out);
  c->decode_err = 0;
  st = capn_getp(capn_root(c), 0, 1);
  out = capn_dyn_to_json(&box, st, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(pretty, out);
  EXPECT_EQ(err, c->decode_err);
  free(out);
}

TEST(JsonAnn, DataElemKindMatchesBase) {
  struct capn c;
  capn_ptr bad, blob, inner, slist;
  struct capn_segment *seg;
  unsigned char *b;

  capn_init_malloc(&c);
  bad = capn_new_list(capn_root(&c).seg, 2, 4, 0);
  ASSERT_NE(CAPN_NULL, bad.type);
  b = (unsigned char *)bad.data;
  b[0] = 68;
  b[1] = 51;
  b[2] = 34;
  b[3] = 17;
  b[4] = 136;
  b[5] = 119;
  b[6] = 102;
  b[7] = 85;
  expect_data_elem(&c, bad, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  bad = capn_new_list(capn_root(&c).seg, 1, 4, 0);
  ASSERT_NE(CAPN_NULL, bad.type);
  b = (unsigned char *)bad.data;
  b[0] = 68;
  b[1] = 51;
  b[2] = 34;
  b[3] = 17;
  expect_data_elem(&c, bad, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  bad = capn_new_list(capn_root(&c).seg, 2, 2, 0);
  ASSERT_NE(CAPN_NULL, bad.type);
  b = (unsigned char *)bad.data;
  b[0] = 52;
  b[1] = 18;
  b[2] = 120;
  b[3] = 86;
  expect_data_elem(&c, bad, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  bad = capn_new_list(capn_root(&c).seg, 1, 8, 0);
  ASSERT_NE(CAPN_NULL, bad.type);
  b = (unsigned char *)bad.data;
  b[0] = 1;
  expect_data_elem(&c, bad, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  bad = capn_new_list(capn_root(&c).seg, 0, 4, 0);
  ASSERT_NE(CAPN_NULL, bad.type);
  expect_data_elem(&c, bad, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  inner = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, inner.type);
  expect_data_elem(&c, inner, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  slist = capn_new_struct_list(capn_root(&c).seg, 1, 8, 0);
  ASSERT_NE(CAPN_NULL, slist.type);
  expect_data_elem(&c, slist, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);

  capn_init_malloc(&c);
  blob = capn_new_list(capn_root(&c).seg, 1, 1, 0);
  ASSERT_NE(CAPN_NULL, blob.type);
  blob.data[0] = 7;
  expect_data_elem(&c, blob, "{\"xs\":[[7]]}", "{\"xs\": [[7]]}", 0);
  capn_free(&c);

  capn_init_malloc(&c);
  blob = capn_new_list(capn_root(&c).seg, 0, 1, 0);
  ASSERT_NE(CAPN_NULL, blob.type);
  expect_data_elem(&c, blob, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 0);
  capn_free(&c);

  capn_init_malloc(&c);
  seg = tight_seg(NULL, 0, 8);
  ASSERT_NE(nullptr, seg);
  seg->len = seg->cap;
  b = (unsigned char *)seg->data;
  b[0] = 68;
  b[1] = 51;
  b[2] = 34;
  b[3] = 17;
  b[4] = 136;
  b[5] = 119;
  b[6] = 102;
  b[7] = 85;
  capn_append_segment(&c, seg);
  memset(&bad, 0, sizeof bad);
  bad.type = CAPN_LIST;
  bad.datasz = 4;
  bad.len = 2;
  bad.data = seg->data;
  bad.seg = seg;
  {
    capn_ptr root = capn_new_struct(capn_root(&c).seg, 0, 1);
    capn_ptr list = capn_new_ptr_list(root.seg, 1);
    ASSERT_EQ(0, capn_setp(list, 0, bad));
    ASSERT_EQ(6, (int)((unsigned char)list.data[0] & 7));
    capn_free(&c);
  }
  capn_init_malloc(&c);
  seg = tight_seg(NULL, 0, 8);
  ASSERT_NE(nullptr, seg);
  seg->len = seg->cap;
  b = (unsigned char *)seg->data;
  b[0] = 68;
  b[1] = 51;
  b[2] = 34;
  b[3] = 17;
  b[4] = 136;
  b[5] = 119;
  b[6] = 102;
  b[7] = 85;
  capn_append_segment(&c, seg);
  memset(&bad, 0, sizeof bad);
  bad.type = CAPN_LIST;
  bad.datasz = 4;
  bad.len = 2;
  bad.data = seg->data;
  bad.seg = seg;
  expect_data_elem(&c, bad, "{\"xs\":[[]]}", "{\"xs\": [[]]}", 1);
  capn_free(&c);
}

/* A null union arm encodes the arm default.
 * Text is "".
 * A struct is that struct's defaults.
 * A list or data arm is [].
 * A group does the same.
 * Those documents match the base. */
TEST(JsonAnn, NullUnionArmMatchesBase) {
  struct capn_dyn_field leafx, arms[4], gfield, nfield, fields[2];
  struct capn_dyn_struct leaf, empty, hold, ehold, wrap;
  struct capn_dyn_type el;
  struct capn c;
  capn_ptr root;
  char *out;
  int disc;

  zfield(&leafx, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &leafx, 1);
  leaf.data_words = 1;
  zstruct(&empty, "Empty", 0, NULL, 0);

  zfield(&arms[0], "a", CAPN_DYN_TEXT);
  arms[0].discriminant = 0;
  zfield(&arms[1], "b", CAPN_DYN_STRUCT);
  arms[1].discriminant = 1;
  arms[1].type.st = &leaf;
  zfield(&arms[2], "c", CAPN_DYN_LIST);
  arms[2].discriminant = 2;
  memset(&el, 0, sizeof el);
  el.kind = CAPN_DYN_INT32;
  arms[2].type.elem = &el;
  zfield(&arms[3], "d", CAPN_DYN_DATA);
  arms[3].discriminant = 3;

  zstruct(&hold, "Hold", 1, arms, 4);
  hold.data_words = 1;
  hold.union_count = 4;
  hold.union_offset = 0;

  const char *want[] = {"{\"a\":\"\"}", "{\"b\":{\"x\":0}}", "{\"c\":[]}", "{\"d\":[]}"};
  for (disc = 0; disc < 4; disc++) {
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    capn_write16(root, 0, (uint16_t)disc);
    out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << disc;
    EXPECT_STREQ(want[disc], out) << disc;
    free(out);
    capn_free(&c);
  }

  arms[1].type.st = &empty;
  zstruct(&ehold, "EHold", 1, arms, 4);
  ehold.data_words = 1;
  ehold.union_count = 4;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(root, 0, 1);
  out = capn_dyn_to_json(&ehold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"b\":{}}", out);
  free(out);
  capn_free(&c);
  arms[1].type.st = &leaf;

  zfield(&gfield, "u", CAPN_DYN_STRUCT);
  gfield.is_group = 1;
  gfield.type.st = &hold;
  zfield(&nfield, "n", CAPN_DYN_UINT32);
  nfield.offset = 16;
  fields[0] = gfield;
  fields[1] = nfield;
  zstruct(&wrap, "Wrap", 1, fields, 2);
  wrap.data_words = 2;
  const char *gwant[] = {
    "{\"u\":{\"a\":\"\"},\"n\":0}",
    "{\"u\":{\"b\":{\"x\":0}},\"n\":0}",
    "{\"u\":{\"c\":[]},\"n\":0}",
    "{\"u\":{\"d\":[]},\"n\":0}",
  };
  for (disc = 0; disc < 4; disc++) {
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 16, 1);
    capn_write16(root, 0, (uint16_t)disc);
    out = capn_dyn_to_json(&wrap, root, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << disc;
    EXPECT_STREQ(gwant[disc], out) << disc;
    free(out);
    capn_free(&c);
  }
}

/* A wrong-kind pointer stays in the document.
 * Compact and pretty match the base on gcc and clang.
 * A real far pointer is tag 2.
 * A real double-far pointer is tag 6.
 * An empty struct and an interface stay on their near tags. */
struct kind_row {
  const char *field;
  const char *kind;
  const char *place;
  int tag;
  const char *compact;
  int ec;
  const char *pretty;
  int ep;
};

static const struct kind_row k_kind[] = {
  {"empty", "null", "near", 0, "{}", 0, "{}", 0},
  {"box", "null", "near", 0, "{}", 0, "{}", 0},
  {"list", "null", "near", 0, "{}", 0, "{}", 0},
  {"text", "null", "near", 0, "{}", 0, "{}", 0},
  {"data", "null", "near", 0, "{}", 0, "{}", 0},
  {"empty", "empty-struct", "near", 4, "{\"inner\":{}}", 0, "{\"inner\": {}}", 0},
  {"box", "empty-struct", "near", 4, "{\"inner\":{\"x\":0}}", 0, "{\"inner\": {\"x\": 0}}", 0},
  {"list", "empty-struct", "near", 4, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "empty-struct", "near", 4, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "empty-struct", "near", 4, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "empty-struct", "far", 4, "{\"inner\":{}}", 0, "{\"inner\": {}}", 0},
  {"box", "empty-struct", "far", 4, "{\"inner\":{\"x\":0}}", 0, "{\"inner\": {\"x\": 0}}", 0},
  {"list", "empty-struct", "far", 4, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "empty-struct", "far", 4, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "empty-struct", "far", 4, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "empty-struct", "dfar", 4, "{\"inner\":{}}", 0, "{\"inner\": {}}", 0},
  {"box", "empty-struct", "dfar", 4, "{\"inner\":{\"x\":0}}", 0, "{\"inner\": {\"x\": 0}}", 0},
  {"list", "empty-struct", "dfar", 4, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "empty-struct", "dfar", 4, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "empty-struct", "dfar", 4, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "struct-u32", "near", 0, "{\"inner\":{}}", 0, "{\"inner\": {}}", 0},
  {"box", "struct-u32", "near", 0, "{\"inner\":{\"x\":4}}", 0, "{\"inner\": {\"x\": 4}}", 0},
  {"list", "struct-u32", "near", 0, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "struct-u32", "near", 0, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "struct-u32", "near", 0, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "struct-u32", "far", 2, "{\"inner\":{}}", 0, "{\"inner\": {}}", 0},
  {"box", "struct-u32", "far", 2, "{\"inner\":{\"x\":4}}", 0, "{\"inner\": {\"x\": 4}}", 0},
  {"list", "struct-u32", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "struct-u32", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "struct-u32", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "struct-u32", "dfar", 6, "{\"inner\":{}}", 0, "{\"inner\": {}}", 0},
  {"box", "struct-u32", "dfar", 6, "{\"inner\":{\"x\":4}}", 0, "{\"inner\": {\"x\": 4}}", 0},
  {"list", "struct-u32", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "struct-u32", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "struct-u32", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-void", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-void", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-void", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-void", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-void", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-void", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-void", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-void", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-void", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-void", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-void", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-void", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-void", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-void", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-void", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-bit", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-bit", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-bit", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-bit", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-bit", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-bit", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-bit", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-bit", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-bit", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-bit", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-bit", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-bit", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-bit", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-bit", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-bit", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-byte", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-byte", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-byte", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-byte", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-byte", "near", 1, "{\"d\":[7]}", 0, "{\"d\": [7]}", 0},
  {"empty", "list-byte", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-byte", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-byte", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-byte", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-byte", "far", 2, "{\"d\":[7]}", 0, "{\"d\": [7]}", 0},
  {"empty", "list-byte", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-byte", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-byte", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-byte", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-byte", "dfar", 6, "{\"d\":[7]}", 0, "{\"d\": [7]}", 0},
  {"empty", "list-byte0", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-byte0", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-byte0", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-byte0", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-byte0", "near", 1, "{\"d\":[]}", 0, "{\"d\": []}", 0},
  {"empty", "list-byte0", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-byte0", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-byte0", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-byte0", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-byte0", "far", 2, "{\"d\":[]}", 0, "{\"d\": []}", 0},
  {"empty", "list-byte0", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-byte0", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-byte0", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-byte0", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-byte0", "dfar", 6, "{\"d\":[]}", 0, "{\"d\": []}", 0},
  {"empty", "list-u16", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u16", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u16", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-u16", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u16", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u16", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u16", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u16", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-u16", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u16", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u16", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u16", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u16", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-u16", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u16", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u32", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u32", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u32", "near", 1, "{\"xs\":[9]}", 0, "{\"xs\": [9]}", 0},
  {"text", "list-u32", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u32", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u32", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u32", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u32", "far", 2, "{\"xs\":[9]}", 0, "{\"xs\": [9]}", 0},
  {"text", "list-u32", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u32", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u32", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u32", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u32", "dfar", 6, "{\"xs\":[9]}", 0, "{\"xs\": [9]}", 0},
  {"text", "list-u32", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u32", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u64", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u64", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u64", "near", 1, "{\"xs\":[11]}", 0, "{\"xs\": [11]}", 0},
  {"text", "list-u64", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u64", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u64", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u64", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u64", "far", 2, "{\"xs\":[11]}", 0, "{\"xs\": [11]}", 0},
  {"text", "list-u64", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u64", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-u64", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-u64", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-u64", "dfar", 6, "{\"xs\":[11]}", 0, "{\"xs\": [11]}", 0},
  {"text", "list-u64", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-u64", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-ptr", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-ptr", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-ptr", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-ptr", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-ptr", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-ptr", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-ptr", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-ptr", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-ptr", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-ptr", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-ptr", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-ptr", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-ptr", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "list-ptr", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-ptr", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-struct", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-struct", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-struct", "near", 1, "{\"xs\":[0]}", 0, "{\"xs\": [0]}", 0},
  {"text", "list-struct", "near", 1, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-struct", "near", 1, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-struct", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-struct", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-struct", "far", 2, "{\"xs\":[0]}", 0, "{\"xs\": [0]}", 0},
  {"text", "list-struct", "far", 2, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-struct", "far", 2, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "list-struct", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "list-struct", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "list-struct", "dfar", 6, "{\"xs\":[0]}", 0, "{\"xs\": [0]}", 0},
  {"text", "list-struct", "dfar", 6, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "list-struct", "dfar", 6, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "text", "near", 1, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "text", "near", 1, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "text", "near", 1, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "text", "near", 1, "{\"t\":\"a\"}", 0, "{\"t\": \"a\"}", 0},
  {"data", "text", "near", 1, "{\"d\":[97,0]}", 0, "{\"d\": [97, 0]}", 0},
  {"empty", "text", "far", 2, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "text", "far", 2, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "text", "far", 2, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "text", "far", 2, "{\"t\":\"a\"}", 0, "{\"t\": \"a\"}", 0},
  {"data", "text", "far", 2, "{\"d\":[97,0]}", 0, "{\"d\": [97, 0]}", 0},
  {"empty", "text", "dfar", 6, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "text", "dfar", 6, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "text", "dfar", 6, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "text", "dfar", 6, "{\"t\":\"a\"}", 0, "{\"t\": \"a\"}", 0},
  {"data", "text", "dfar", 6, "{\"d\":[97,0]}", 0, "{\"d\": [97, 0]}", 0},
  {"empty", "iface", "near", 3, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "iface", "near", 3, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "iface", "near", 3, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "iface", "near", 3, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "iface", "near", 3, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "iface", "far", 3, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "iface", "far", 3, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "iface", "far", 3, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "iface", "far", 3, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "iface", "far", 3, "{\"d\":[]}", 1, "{\"d\": []}", 1},
  {"empty", "iface", "dfar", 3, "{\"inner\":{}}", 1, "{\"inner\": {}}", 1},
  {"box", "iface", "dfar", 3, "{\"inner\":{\"x\":0}}", 1, "{\"inner\": {\"x\": 0}}", 1},
  {"list", "iface", "dfar", 3, "{\"xs\":[]}", 1, "{\"xs\": []}", 1},
  {"text", "iface", "dfar", 3, "{\"t\":\"\"}", 1, "{\"t\": \"\"}", 1},
  {"data", "iface", "dfar", 3, "{\"d\":[]}", 1, "{\"d\": []}", 1},
};


static struct capn_segment *kind_room(struct capn *c, size_t cap) {
  size_t bytes = sizeof(struct capn_segment) + cap;
  struct capn_segment *s = (struct capn_segment *)calloc(1, bytes);

  if (s == NULL)
    return NULL;
  s->data = (char *)(s + 1);
  s->cap = cap;
  s->user = s;
  capn_append_segment(c, s);
  return s;
}

static capn_ptr kind_payload(struct capn_segment *seg, const char *kind) {
  capn_ptr p;

  memset(&p, 0, sizeof p);
  if (strcmp(kind, "null") == 0)
    return p;
  if (strcmp(kind, "empty-struct") == 0)
    return capn_new_struct(seg, 0, 0);
  if (strcmp(kind, "struct-u32") == 0) {
    p = capn_new_struct(seg, 8, 0);
    if (p.type != CAPN_NULL)
      capn_write32(p, 0, 4);
    return p;
  }
  if (strcmp(kind, "list-void") == 0)
    return capn_new_list(seg, 2, 0, 0);
  if (strcmp(kind, "list-bit") == 0)
    return capn_new_list1(seg, 3).p;
  if (strcmp(kind, "list-byte") == 0) {
    p = capn_new_list(seg, 1, 1, 0);
    if (p.data != NULL)
      p.data[0] = 7;
    return p;
  }
  if (strcmp(kind, "list-byte0") == 0)
    return capn_new_list(seg, 0, 1, 0);
  if (strcmp(kind, "list-u16") == 0) {
    capn_list16 l = capn_new_list16(seg, 1);
    capn_set16(l, 0, 3);
    return l.p;
  }
  if (strcmp(kind, "list-u32") == 0) {
    capn_list32 l = capn_new_list32(seg, 1);
    capn_set32(l, 0, 9);
    return l.p;
  }
  if (strcmp(kind, "list-u64") == 0) {
    capn_list64 l = capn_new_list64(seg, 1);
    capn_set64(l, 0, 11);
    return l.p;
  }
  if (strcmp(kind, "list-ptr") == 0)
    return capn_new_ptr_list(seg, 1);
  if (strcmp(kind, "list-struct") == 0)
    return capn_new_struct_list(seg, 1, 8, 0);
  if (strcmp(kind, "text") == 0)
    return capn_new_string(seg, "a", 1);
  if (strcmp(kind, "iface") == 0)
    return capn_new_interface(seg, 0, 0);
  return p;
}

/* Every struct, list, text, and data field.
 * Every other pointer kind, near, far, and double-far. */
TEST(JsonAnn, WrongKindFieldMatchesBase) {
  struct capn_dyn_field xf, emptyf, listf, textf, dataf, boxf;
  struct capn_dyn_struct leaf, empty, hold_empty, hold_box, hold_list;
  struct capn_dyn_struct hold_text, hold_data;
  struct capn_dyn_type u32;
  const struct capn_dyn_struct *schema;
  size_t i;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zstruct(&empty, "Empty", 0, NULL, 0);
  zfield(&emptyf, "inner", CAPN_DYN_STRUCT);
  emptyf.type.st = &empty;
  zstruct(&hold_empty, "Hold", 1, &emptyf, 1);
  zfield(&boxf, "inner", CAPN_DYN_STRUCT);
  boxf.type.st = &leaf;
  zstruct(&hold_box, "Hold", 1, &boxf, 1);
  memset(&u32, 0, sizeof u32);
  u32.kind = CAPN_DYN_UINT32;
  zfield(&listf, "xs", CAPN_DYN_LIST);
  listf.type.elem = &u32;
  zstruct(&hold_list, "Hold", 1, &listf, 1);
  zfield(&textf, "t", CAPN_DYN_TEXT);
  zstruct(&hold_text, "Hold", 1, &textf, 1);
  zfield(&dataf, "d", CAPN_DYN_DATA);
  zstruct(&hold_data, "Hold", 1, &dataf, 1);

  for (i = 0; i < sizeof k_kind / sizeof k_kind[0]; i++) {
    const struct kind_row *row = &k_kind[i];
    struct capn c;
    capn_ptr root, tgt;
    char *compact, *pretty;
    uint64_t word;
    int place;

    if (strcmp(row->field, "empty") == 0)
      schema = &hold_empty;
    else if (strcmp(row->field, "box") == 0)
      schema = &hold_box;
    else if (strcmp(row->field, "list") == 0)
      schema = &hold_list;
    else if (strcmp(row->field, "text") == 0)
      schema = &hold_text;
    else
      schema = &hold_data;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_NE(CAPN_NULL, root.type) << row->field << row->kind << row->place;
    if (strcmp(row->kind, "null") != 0) {
      if (strcmp(row->place, "near") == 0) {
        tgt = kind_payload(root.seg, row->kind);
        ASSERT_EQ(0, capn_setp(root, 0, tgt)) << row->kind << row->place;
      } else {
        struct capn_segment *seg = kind_room(&c, 4096);
        ASSERT_NE(nullptr, seg);
        tgt = kind_payload(seg, row->kind);
        if (strcmp(row->place, "dfar") == 0)
          seg->len = seg->cap;
        ASSERT_EQ(0, capn_setp(root, 0, tgt)) << row->kind << row->place;
      }
    }
    word = capn_flip64(*(uint64_t *)root.data);
    EXPECT_EQ(row->tag, (int)(word & 7)) << row->field << row->kind << row->place;
    c.decode_err = 0;
    compact = capn_dyn_to_json(schema, root, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, compact) << row->field << row->kind << row->place;
    EXPECT_STREQ(row->compact, compact) << row->field << row->kind << row->place;
    EXPECT_EQ(row->ec, c.decode_err) << row->field << row->kind << row->place;
    c.decode_err = 0;
    pretty = capn_dyn_to_json(schema, root, 0);
    ASSERT_NE(nullptr, pretty) << row->field << row->kind << row->place;
    EXPECT_STREQ(row->pretty, pretty) << row->field << row->kind << row->place;
    EXPECT_EQ(row->ep, c.decode_err) << row->field << row->kind << row->place;
    place = 0;
    if (strcmp(row->place, "far") == 0)
      place = 2;
    else if (strcmp(row->place, "dfar") == 0)
      place = 6;
    if (strcmp(row->kind, "empty-struct") != 0 && strcmp(row->kind, "iface") != 0 &&
        strcmp(row->kind, "null") != 0 && place != 0) {
      EXPECT_EQ(place, (int)(word & 7)) << row->kind << row->place;
    }
    free(compact);
    free(pretty);
    capn_free(&c);
  }
}

/* A far pointer to a missing segment makes 1.4.0 raise.
 * A double-far pointer, a far pad, and a bad tag do too.
 * A capability word with an offset field does too.
 * A struct word aimed past the end does too.
 * Data, text, list, and struct fields share these cases.
 * The encode returns no document and decode_err is 1. */
TEST(JsonAnn, UnresolvedPointerIsAbsent) {
  struct capn_dyn_field dataf, textf, listf, boxf, xf;
  struct capn_dyn_struct leaf, hold_data, hold_text, hold_list, hold_box;
  struct capn_dyn_type u32;
  const struct capn_dyn_struct *schema;
  static const char *fields[] = {"data", "text", "list", "struct"};
  static const char *hows[] = {
    "far-miss", "dfar-miss", "dfar-land", "far-oob", "near-oob", "bad-tag",
    "bad-cap"
  };
  size_t fi, hi;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&dataf, "d", CAPN_DYN_DATA);
  zstruct(&hold_data, "Hold", 1, &dataf, 1);
  zfield(&textf, "t", CAPN_DYN_TEXT);
  zstruct(&hold_text, "Hold", 1, &textf, 1);
  memset(&u32, 0, sizeof u32);
  u32.kind = CAPN_DYN_UINT32;
  zfield(&listf, "xs", CAPN_DYN_LIST);
  listf.type.elem = &u32;
  zstruct(&hold_list, "Hold", 1, &listf, 1);
  zfield(&boxf, "inner", CAPN_DYN_STRUCT);
  boxf.type.st = &leaf;
  zstruct(&hold_box, "Hold", 1, &boxf, 1);

  for (fi = 0; fi < 4; fi++) {
    for (hi = 0; hi < 7; hi++) {
      struct capn c;
      struct capn_segment *seg;
      capn_ptr root;
      char *compact, *pretty;

      if (strcmp(fields[fi], "data") == 0)
        schema = &hold_data;
      else if (strcmp(fields[fi], "text") == 0)
        schema = &hold_text;
      else if (strcmp(fields[fi], "list") == 0)
        schema = &hold_list;
      else
        schema = &hold_box;
      capn_init_malloc(&c);
      root = capn_new_struct(capn_root(&c).seg, 0, 1);
      ASSERT_NE(CAPN_NULL, root.type) << fields[fi] << hows[hi];
      if (strcmp(hows[hi], "far-miss") == 0) {
        put_le64(root.data, 2ull | (5ull << 32));
      } else if (strcmp(hows[hi], "dfar-miss") == 0) {
        put_le64(root.data, 6ull | (5ull << 32));
      } else if (strcmp(hows[hi], "near-oob") == 0) {
        put_le64(root.data, (100ull << 2) | (1ull << 32));
      } else if (strcmp(hows[hi], "bad-cap") == 0) {
        put_le64(root.data, 3ull | (1ull << 2));
      } else if (strcmp(hows[hi], "far-oob") == 0) {
        seg = kind_room(&c, 8);
        ASSERT_NE(nullptr, seg);
        seg->len = 8;
        put_le64(root.data, 2ull | (10ull << 3) | (1ull << 32));
      } else if (strcmp(hows[hi], "bad-tag") == 0) {
        seg = kind_room(&c, 16);
        ASSERT_NE(nullptr, seg);
        seg->len = 16;
        put_le64(seg->data, 1ull << 32);
        put_le64(seg->data + 8, 1ull << 32);
        put_le64(root.data, 6ull | (1ull << 32));
      } else {
        seg = kind_room(&c, 16);
        ASSERT_NE(nullptr, seg);
        seg->len = 16;
        put_le64(seg->data, 2ull | (5ull << 32));
        put_le64(seg->data + 8, 1ull << 32);
        put_le64(root.data, 6ull | (1ull << 32));
      }
      c.decode_err = 0;
      compact = capn_dyn_to_json(schema, root, CAPN_DYN_COMPACT);
      EXPECT_EQ(nullptr, compact) << fields[fi] << hows[hi];
      EXPECT_EQ(1, c.decode_err) << fields[fi] << hows[hi];
      c.decode_err = 0;
      pretty = capn_dyn_to_json(schema, root, 0);
      EXPECT_EQ(nullptr, pretty) << fields[fi] << hows[hi];
      EXPECT_EQ(1, c.decode_err) << fields[fi] << hows[hi];
      free(compact);
      free(pretty);
      capn_free(&c);
    }
  }

  {
    struct capn c;
    struct capn_segment *seg;
    capn_ptr root, blob;
    char *out;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 1);
    seg = kind_room(&c, 64);
    ASSERT_NE(nullptr, seg);
    blob = capn_new_list(seg, 1, 1, 0);
    ASSERT_NE(CAPN_NULL, blob.type);
    blob.data[0] = 7;
    ASSERT_EQ(0, capn_setp(root, 0, blob));
    c.decode_err = 0;
    out = capn_dyn_to_json(&hold_data, root, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\":[7]}", out);
    EXPECT_EQ(0, c.decode_err);
    free(out);
    capn_free(&c);
  }
}

/* An in-range double-far pad whose inner far names a missing segment
 * charges the 16-byte pad once.
 * Compact and spaced both stop there.
 * The encode returns no document and decode_err is 1. */
TEST(JsonAnn, DoubleFarPadChargesOnce) {
  struct capn_dyn_field xf, boxf;
  struct capn_dyn_struct leaf, hold;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root;
  char *out;
  int flags;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&boxf, "inner", CAPN_DYN_STRUCT);
  boxf.type.st = &leaf;
  zstruct(&hold, "Hold", 1, &boxf, 1);
  for (flags = 0; flags < 2; flags++) {
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_NE(CAPN_NULL, root.type) << flags;
    seg = kind_room(&c, 16);
    ASSERT_NE(nullptr, seg) << flags;
    seg->len = 16;
    put_le64(seg->data, 2ull | (5ull << 32));
    put_le64(seg->data + 8, 1ull << 32);
    put_le64(root.data, 6ull | (1ull << 32));
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_EQ(16u, c.traversal_used) << flags;
    free(out);
    capn_free(&c);
  }
}

/* A double-far pad that fits once, whose inner far names a segment the
 * message never loaded, is a bounds error. The limit is 24 bytes: the
 * 16-byte pad fits, and a second charge of that pad is above the limit.
 * The integer beside the pointer is dropped with the document.
 * traversal_used stays 16. decode_err is 1. The limit is restored.
 * Cap'n Proto 1.4.0 reports an unknown segment once that pad is paid,
 * which is the bounds error. scripts/cpp14-hard-probe.cpp records the
 * getSegment counts and the exception text. */
TEST(JsonAnn, DoubleFarMissingSegmentDropsTheSibling) {
  struct capn_dyn_field fs[2], xf;
  struct capn_dyn_struct leaf, hold;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root;
  char *out;
  int flags;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "inner", CAPN_DYN_STRUCT);
  fs[1].offset = 0;
  fs[1].type.st = &leaf;
  zstruct(&hold, "Hold", 1, fs, 2);
  hold.data_words = 1;
  for (flags = 0; flags < 2; flags++) {
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    ASSERT_NE(CAPN_NULL, root.type) << flags;
    capn_write32(root, 0, 7);
    seg = kind_room(&c, 16);
    ASSERT_NE(nullptr, seg) << flags;
    seg->len = 16;
    put_le64(seg->data, 2ull | (5ull << 32));
    put_le64(seg->data + 8, 1ull << 32);
    put_le64(root.data + root.datasz, 6ull | (1ull << 32));
    c.decode_err = 0;
    c.traversal_used = 0;
    c.traversal_limit = 24;
    out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_EQ(16u, c.traversal_used) << flags;
    EXPECT_EQ(24u, c.traversal_limit) << flags;
    free(out);
    capn_free(&c);
  }
}

/* A single-far landing pad that is in range, with the traversal limit
 * too small for that pad, stops on the traversal code.
 * The integer beside the pointer remains.
 * A hard-error code for that pad drops the document. */
TEST(JsonAnn, FarLandingChargeKeepsTheSibling) {
  struct capn_dyn_field fs[2], xf;
  struct capn_dyn_struct leaf, hold;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root;
  char *out;
  uint64_t word;
  int flags;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "inner", CAPN_DYN_STRUCT);
  fs[1].offset = 0;
  fs[1].type.st = &leaf;
  zstruct(&hold, "Hold", 1, fs, 2);
  hold.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 7);
  seg = kind_room(&c, 8);
  ASSERT_NE(nullptr, seg);
  seg->len = 8;
  put_le64(seg->data, 0);
  word = 2ull | (1ull << 32);
  put_le64(root.data + 8, word);
  for (flags = 0; flags < 2; flags++) {
    c.traversal_limit = 4;
    c.traversal_used = 0;
    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    if (flags == 0)
      EXPECT_STREQ("{\"k\":7}", out);
    else
      EXPECT_STREQ("{\"k\": 7}", out);
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

struct pin_supply {
  int calls[4];
  struct capn_segment *seg[4];
};

static struct capn_segment *pin_lookup(void *user, uint32_t id) {
  struct pin_supply *box = (struct pin_supply *) user;

  if (id < 4)
    box->calls[id] += 1;
  if (id < 4 && box->seg[id] != NULL)
    return box->seg[id];
  return NULL;
}

static struct capn_segment *pin_loose(const uint64_t *words, size_t nwords) {
  size_t cap = nwords * 8;
  struct capn_segment *s =
      (struct capn_segment *) calloc(1, sizeof *s + cap);
  size_t i;

  if (s == NULL)
    return NULL;
  s->data = (char *) (s + 1);
  s->cap = cap;
  s->len = cap;
  s->user = s;
  for (i = 0; i < nwords; i++)
    put_le64(s->data + i * 8, words[i]);
  return s;
}

static void pin_hold(struct capn_dyn_struct *leaf, struct capn_dyn_struct *hold,
                     struct capn_dyn_field *fs, struct capn_dyn_field *xf) {
  zfield(xf, "x", CAPN_DYN_UINT32);
  zstruct(leaf, "Leaf", 0, xf, 1);
  leaf->data_words = 1;
  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "inner", CAPN_DYN_STRUCT);
  fs[1].offset = 0;
  fs[1].type.st = leaf;
  zstruct(hold, "Hold", 1, fs, 2);
  hold->data_words = 1;
}

/* dfar-live at 6 words, with a lookup that returns the pad and the leaf.
 * Cap'n Proto 1.4.0 omits the field and keeps the document.
 * The leaf segment is requested. The integer beside the pointer remains. */
TEST(JsonAnn, DfarLiveLimit6OmitsTheField) {
  struct capn_dyn_field fs[2], xf;
  struct capn_dyn_struct leaf, hold;
  struct capn_segment *pad;
  struct capn_segment *live;
  uint64_t pad_words[2];
  uint64_t leaf_word;
  int flags;

  pin_hold(&leaf, &hold, fs, &xf);
  pad_words[0] = 2ull | (2ull << 32);
  pad_words[1] = 1ull << 32;
  leaf_word = 9ull;
  for (flags = 0; flags < 2; flags++) {
    struct capn c;
    struct capn_segment *seg;
    struct pin_supply local;
    char buf[24];
    capn_ptr root;
    char *out;
    int pad_linked, live_linked;
    const char *want = flags == 0 ? "{\"k\":7}" : "{\"k\": 7}";

    pad = pin_loose(pad_words, 2);
    live = pin_loose(&leaf_word, 1);
    ASSERT_NE(nullptr, pad) << flags;
    ASSERT_NE(nullptr, live) << flags;
    memset(&local, 0, sizeof local);
    local.seg[1] = pad;
    local.seg[2] = live;
    memset(buf, 0, sizeof buf);
    put_le64(buf, (1ull << 32) | (1ull << 48));
    put_le64(buf + 8, 7ull);
    put_le64(buf + 16, 6ull | (1ull << 32));
    capn_init_malloc(&c);
    seg = capn_root(&c).seg;
    ASSERT_NE(nullptr, seg) << flags;
    seg->data = buf;
    seg->cap = sizeof buf;
    seg->len = sizeof buf;
    c.lookup = pin_lookup;
    c.user = &local;
    c.segnum = 3;
    c.nesting_limit = 64;
    c.traversal_limit = 48;
    c.traversal_used = 0;
    c.decode_err = 0;
    root = capn_getp(capn_root(&c), 0, 1);
    ASSERT_EQ(CAPN_STRUCT, root.type) << flags;
    out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    printf("dfar-live limit 6 flags %d doc %s calls s1=%d s2=%d err %d\n",
           flags, out != NULL ? out : "dropped", local.calls[1], local.calls[2],
           c.decode_err);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ(want, out);
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_GE(local.calls[2], 1) << flags;
    EXPECT_EQ(48u, c.traversal_limit) << flags;
    free(out);
    pad_linked = pad->capn != NULL;
    live_linked = live->capn != NULL;
    capn_free(&c);
    if (!pad_linked)
      free(pad->user);
    if (!live_linked)
      free(live->user);
  }
}

/* far-unloaded at 4 words, with a lookup that returns the landing segment.
 * Cap'n Proto 1.4.0 omits the field and keeps the document.
 * The landing segment is requested. The integer beside the pointer remains. */
TEST(JsonAnn, FarUnloadedLimit4OmitsTheField) {
  struct capn_dyn_field fs[2], xf;
  struct capn_dyn_struct leaf, hold;
  struct capn_segment *land;
  uint64_t land_word;
  int flags;

  pin_hold(&leaf, &hold, fs, &xf);
  land_word = 0ull;
  for (flags = 0; flags < 2; flags++) {
    struct capn c;
    struct capn_segment *seg;
    struct pin_supply local;
    char buf[24];
    capn_ptr root;
    char *out;
    int land_linked;
    const char *want = flags == 0 ? "{\"k\":7}" : "{\"k\": 7}";

    land = pin_loose(&land_word, 1);
    ASSERT_NE(nullptr, land) << flags;
    memset(&local, 0, sizeof local);
    local.seg[1] = land;
    memset(buf, 0, sizeof buf);
    put_le64(buf, (1ull << 32) | (1ull << 48));
    put_le64(buf + 8, 7ull);
    put_le64(buf + 16, 2ull | (1ull << 32));
    capn_init_malloc(&c);
    seg = capn_root(&c).seg;
    ASSERT_NE(nullptr, seg) << flags;
    seg->data = buf;
    seg->cap = sizeof buf;
    seg->len = sizeof buf;
    c.lookup = pin_lookup;
    c.user = &local;
    c.segnum = 2;
    c.nesting_limit = 64;
    c.traversal_limit = 32;
    c.traversal_used = 0;
    c.decode_err = 0;
    root = capn_getp(capn_root(&c), 0, 1);
    ASSERT_EQ(CAPN_STRUCT, root.type) << flags;
    out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    printf("far-unloaded limit 4 flags %d doc %s calls s1=%d err %d\n",
           flags, out != NULL ? out : "dropped", local.calls[1], c.decode_err);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ(want, out);
    EXPECT_EQ(1, c.decode_err) << flags;
    EXPECT_GE(local.calls[1], 1) << flags;
    EXPECT_EQ(32u, c.traversal_limit) << flags;
    free(out);
    land_linked = land->capn != NULL;
    capn_free(&c);
    if (!land_linked)
      free(land->user);
  }
}

/* A segment whose session pointer is null has no traversal limit to lift.
 * The pointer word is a near struct past the segment, so the follow is null.
 * Compact and spaced both return no document. */
TEST(JsonAnn, NullCapnHardFollowDropsTheDocument) {
  struct capn_dyn_field fs[2], xf;
  struct capn_dyn_struct leaf, hold;
  struct capn_segment seg;
  capn_ptr root;
  uint64_t words[2];
  char *raw;
  char *out;
  int flags;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "inner", CAPN_DYN_STRUCT);
  fs[1].offset = 0;
  fs[1].type.st = &leaf;
  zstruct(&hold, "Hold", 1, fs, 2);
  hold.data_words = 1;

  raw = (char *) words;
  put_le64(raw, 7);
  put_le64(raw + 8, (100ull << 2) | (1ull << 32));
  memset(&seg, 0, sizeof seg);
  seg.data = raw;
  seg.len = sizeof words;
  seg.cap = sizeof words;
  ASSERT_EQ(nullptr, seg.capn);
  memset(&root, 0, sizeof root);
  root.type = CAPN_STRUCT;
  root.data = raw;
  root.seg = &seg;
  root.datasz = 8;
  root.ptrs = 1;

  for (flags = 0; flags < 2; flags++) {
    out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    free(out);
  }
}

/* A byte list of count 1 encodes [].
 * Text with that word encodes "".
 * A UInt32 list encodes [].
 * Leaf encodes x as 0.
 * A composite list of Leaf encodes [].
 * Each read sets decode_err to 1.
 * Cap'n Proto 1.4.0 reports the bounds error and writes these documents. */
TEST(JsonAnn, OutOfBoundsOffsetRecovers) {
  struct capn_dyn_field dataf, textf, listf, boxf, compf, xf;
  struct capn_dyn_struct leaf, hold_data, hold_text, hold_list, hold_box, hold_comp;
  struct capn_dyn_type u32, leaf_ty;
  struct row {
    const char *kind;
    const struct capn_dyn_struct *schema;
    uint64_t word;
    const char *compact;
    const char *pretty;
  };
  struct row rows[5];
  size_t i;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&dataf, "d", CAPN_DYN_DATA);
  zstruct(&hold_data, "Hold", 1, &dataf, 1);
  zfield(&textf, "t", CAPN_DYN_TEXT);
  zstruct(&hold_text, "Hold", 1, &textf, 1);
  memset(&u32, 0, sizeof u32);
  u32.kind = CAPN_DYN_UINT32;
  zfield(&listf, "xs", CAPN_DYN_LIST);
  listf.type.elem = &u32;
  zstruct(&hold_list, "Hold", 1, &listf, 1);
  zfield(&boxf, "inner", CAPN_DYN_STRUCT);
  boxf.type.st = &leaf;
  zstruct(&hold_box, "Hold", 1, &boxf, 1);
  memset(&leaf_ty, 0, sizeof leaf_ty);
  leaf_ty.kind = CAPN_DYN_STRUCT;
  leaf_ty.st = &leaf;
  zfield(&compf, "comp", CAPN_DYN_LIST);
  compf.type.elem = &leaf_ty;
  zstruct(&hold_comp, "Hold", 1, &compf, 1);

  rows[0] = {"data", &hold_data, 0x0000000a00000191ull, "{\"d\":[]}", "{\"d\": []}"};
  rows[1] = {"text", &hold_text, 0x0000000a00000191ull, "{\"t\":\"\"}", "{\"t\": \"\"}"};
  rows[2] = {"list", &hold_list, 0x0000000c00000191ull, "{\"xs\":[]}", "{\"xs\": []}"};
  rows[3] = {"struct", &hold_box, 0x0000000100000190ull, "{\"inner\":{\"x\":0}}",
             "{\"inner\": {\"x\": 0}}"};
  rows[4] = {"comp", &hold_comp, 0x0000000f00000191ull, "{\"comp\":[]}", "{\"comp\": []}"};

  for (i = 0; i < 5; i++) {
    struct capn c;
    capn_ptr root;
    char *compact, *pretty;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_NE(CAPN_NULL, root.type) << rows[i].kind;
    put_le64(root.data, rows[i].word);
    c.decode_err = 0;
    compact = capn_dyn_to_json(rows[i].schema, root, CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, compact) << rows[i].kind;
    EXPECT_EQ(1, c.decode_err) << rows[i].kind;
    c.decode_err = 0;
    pretty = capn_dyn_to_json(rows[i].schema, root, 0);
    EXPECT_EQ(nullptr, pretty) << rows[i].kind;
    EXPECT_EQ(1, c.decode_err) << rows[i].kind;
    free(compact);
    free(pretty);
    capn_free(&c);
  }
}

/* A struct pointer that names its own word makes 1.4.0 throw.
 * A chain of 70 structs read from the wire does too.
 * Each read returns no document and decode_err is 1.
 * The builder chain encodes in full. */
TEST(JsonAnn, DepthBoundKeepsTheDocument) {
  struct capn_dyn_field bf;
  struct capn_dyn_struct box;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root, cur, st;
  char buf[16];
  char *saved;
  char *out;
  int i;

  zfield(&bf, "p", CAPN_DYN_STRUCT);
  zstruct(&box, "Box", 1, &bf, 1);
  bf.type.st = &box;

  capn_init_malloc(&c);
  seg = capn_root(&c).seg;
  saved = seg->data;
  memset(buf, 0, sizeof buf);
  put_le64(buf, 1ull << 48);
  put_le64(buf + 8, 0x00010000fffffffcull);
  seg->data = buf;
  seg->cap = sizeof buf;
  seg->len = sizeof buf;
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  seg->data = saved;
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 1; i < 70; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(380, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  st = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, st, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(443, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(386, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A flattened child that repeats a sibling key yields no document.
 * An out-of-bounds child makes 1.4.0 raise, so the encode returns no document.
 * A self-pointer and a null child return no document. */
TEST(JsonAnn, FlattenDuplicateKeyIsRejected) {
  struct capn_dyn_field outerf[2], innerf;
  struct capn_dyn_struct inner, outer;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&innerf, "k", CAPN_DYN_INT32);
  zstruct(&inner, "Inner", 0, &innerf, 1);
  inner.data_words = 1;
  zfield(&outerf[0], "k", CAPN_DYN_INT32);
  zfield(&outerf[1], "child", CAPN_DYN_STRUCT);
  outerf[1].type.st = &inner;
  outerf[1].json_flatten = 1;
  zstruct(&outer, "Outer", 1, outerf, 2);
  outer.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 0);
  put_le64(root.data + 8, 0x0000000100000190ull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, 0);
  EXPECT_EQ(nullptr, out);
  free(out);

  put_le64(root.data + 8, 0xfffffffcull | (1ull << 32) | (1ull << 48));
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  free(out);

  put_le64(root.data + 8, 0);
  {
    capn_ptr child = capn_new_struct(root.seg, 8, 0);

    ASSERT_NE(CAPN_NULL, child.type);
    capn_write32(child, 0, 4);
    ASSERT_EQ(0, capn_setp(root, 0, child));
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&innerf, "m", CAPN_DYN_INT32);
  zstruct(&inner, "Inner", 0, &innerf, 1);
  inner.data_words = 1;
  outerf[1].type.st = &inner;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 0);
  put_le64(root.data + 8, 0x0000000100000190ull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A far pointer to a missing segment inside a union makes 1.4.0 raise.
 * Annotated mode and plain mode return no document.
 * decode_err is 1. */
TEST(JsonAnn, UnionFarMissKeepsTheArm) {
  struct capn_dyn_field arms[4], xf;
  struct capn_dyn_struct leaf, hold;
  struct capn_dyn_type el;
  struct capn c;
  capn_ptr root;
  int disc;
  const int modes[] = {CAPN_DYN_COMPACT, 0, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN,
                        CAPN_DYN_PLAIN};

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&arms[0], "a", CAPN_DYN_TEXT);
  arms[0].discriminant = 0;
  zfield(&arms[1], "b", CAPN_DYN_STRUCT);
  arms[1].discriminant = 1;
  arms[1].type.st = &leaf;
  zfield(&arms[2], "c", CAPN_DYN_LIST);
  arms[2].discriminant = 2;
  memset(&el, 0, sizeof el);
  el.kind = CAPN_DYN_INT32;
  arms[2].type.elem = &el;
  zfield(&arms[3], "d", CAPN_DYN_DATA);
  arms[3].discriminant = 3;
  zstruct(&hold, "Hold", 1, arms, 4);
  hold.data_words = 1;
  hold.union_count = 4;
  hold.union_offset = 0;

  for (disc = 0; disc < 4; disc++) {
    char *out;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    ASSERT_NE(CAPN_NULL, root.type);
    capn_write16(root, 0, (uint16_t)disc);
    put_le64(root.data + 8, 2ull | (5ull << 32));
    for (int mode = 0; mode < 4; mode++) {
      c.decode_err = 0;
      out = capn_dyn_to_json(&hold, root, modes[mode]);
      EXPECT_EQ(nullptr, out) << disc << mode;
      EXPECT_EQ(1, c.decode_err) << disc << mode;
      free(out);
    }
    capn_free(&c);
  }
}

/* An offset that lands past the segment makes 1.4.0 raise.
 * The encode returns no document and decode_err is 1.
 * A list whose bytes sit inside the segment still encodes.
 * List of text, list of data, a nested struct, and a flattened struct follow. */
TEST(JsonAnn, OffsetEdgesMatch140) {
  struct capn_dyn_field f, xf, midf;
  struct capn_dyn_struct hold, textbox, databox, nest, mid, leaf, flat;
  struct capn_dyn_type text, data;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root;
  char buf[16];
  char *saved;
  char *out;
  struct row {
    const char *name;
    uint64_t word;
    const char *compact;
    int err;
  };
  struct row rows[4];
  size_t i;

  zfield(&f, "d", CAPN_DYN_DATA);
  zstruct(&hold, "Hold", 1, &f, 1);
  rows[0] = {"end", 1ull | (2ull << 32) | (1ull << 35), "{\"d\":[]}", 1};
  rows[1] = {"past", 0x0000000a00000005ull, "{\"d\":[]}", 1};
  rows[2] = {"low", 0x0000000a80000001ull, "{\"d\":[]}", 1};
  rows[3] = {"high", 0x0000000a7ffffffdull, "{\"d\":[]}", 1};

  capn_init_malloc(&c);
  seg = capn_root(&c).seg;
  saved = seg->data;
  memset(buf, 0, sizeof buf);
  put_le64(buf, 1ull << 48);
  seg->data = buf;
  seg->cap = sizeof buf;
  seg->len = sizeof buf;
  for (i = 0; i < 4; i++) {
    put_le64(buf + 8, rows[i].word);
    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, capn_getp(capn_root(&c), 0, 1), CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, out) << rows[i].name;
    EXPECT_EQ(1, c.decode_err) << rows[i].name;
    free(out);
  }
  put_le64(buf + 8, 0x0000000afffffffdull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, capn_getp(capn_root(&c), 0, 1), CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"d\":[253]}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  seg->data = saved;
  capn_free(&c);

  struct capn_dyn_field tf, df;
  memset(&text, 0, sizeof text);
  text.kind = CAPN_DYN_TEXT;
  memset(&data, 0, sizeof data);
  data.kind = CAPN_DYN_DATA;
  zfield(&tf, "xs", CAPN_DYN_LIST);
  tf.type.elem = &text;
  zstruct(&textbox, "Texts", 1, &tf, 1);
  zfield(&df, "xs", CAPN_DYN_LIST);
  df.type.elem = &data;
  zstruct(&databox, "DataBox", 1, &df, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  put_le64(root.data, 0x0000000e00000191ull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&textbox, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&databox, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&midf, "leaf", CAPN_DYN_STRUCT);
  midf.type.st = &leaf;
  zstruct(&mid, "Mid", 1, &midf, 1);
  zfield(&f, "mid", CAPN_DYN_STRUCT);
  f.type.st = &mid;
  zstruct(&nest, "Nest", 1, &f, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  put_le64(root.data, 0x0000000100000190ull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&nest, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&f, "leaf", CAPN_DYN_STRUCT);
  f.type.st = &leaf;
  f.json_flatten = 1;
  zstruct(&flat, "Flat", 1, &f, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  put_le64(root.data, 0x0000000100000190ull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&flat, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

static int key_decode(const std::string &doc, const char *name, uint32_t *got,
                      struct capn_dyn_error *err) {
  struct capn_dyn_field f;
  struct capn_dyn_struct s;
  struct capn c;
  capn_ptr st;
  int rc;

  zfield(&f, name, CAPN_DYN_UINT32);
  zstruct(&s, "Box", 0, &f, 1);
  s.data_words = 1;
  capn_init_malloc(&c);
  memset(err, 0, sizeof *err);
  rc = capn_dyn_from_json(&s, doc.data(), doc.size(), capn_root(&c).seg, &st, err);
  if (rc == 0)
    *got = capn_read32(st, 0);
  capn_free(&c);
  return rc;
}

/* A plain key from 257 to 1024 bytes sets the field. */
TEST(JsonAnn, LongPlainKey) {
  const int lens[] = {257, 258, 300, 511, 512, 1023, 1024};
  size_t i;

  for (i = 0; i < sizeof lens / sizeof lens[0]; i++) {
    std::string name(lens[i], 'a');
    std::string doc = std::string("{\"") + name + "\":7}";
    struct capn_dyn_error err;
    uint32_t got = 0;

    EXPECT_EQ(0, key_decode(doc, name.c_str(), &got, &err)) << lens[i];
    EXPECT_EQ(7u, got) << lens[i];
  }
}

/* A quote, an escape, or a control sits at 31, 32, and 33.
 * The same three sit in the last 8 bytes.
 * A raw newline stays in the key.
 * Cap'n Proto C++ 1.6.1 JsonCodec keeps it too. */
TEST(JsonAnn, LongKeyStops) {
  const int offs[] = {31, 32, 33, 292, 293, 294, 295, 296, 297, 298, 299};
  size_t i;

  for (i = 0; i < sizeof offs / sizeof offs[0]; i++) {
    int off = offs[i];
    std::string plain(300, 'a');
    std::string esc = plain;
    std::string ctrl = plain;
    std::string quote = plain;
    struct capn_dyn_error err;
    uint32_t got = 0;
    std::string doc;

    esc.replace((size_t)off, 1, "\\\\");
    ctrl[(size_t)off] = '\n';
    quote[(size_t)off] = '"';
    plain[(size_t)off] = '\\';
    doc = std::string("{\"") + esc + "\":7}";
    got = 0;
    EXPECT_EQ(0, key_decode(doc, plain.c_str(), &got, &err)) << off;
    EXPECT_EQ(7u, got) << off;
    doc = std::string("{\"") + ctrl + "\":7}";
    got = 0;
    EXPECT_EQ(0, key_decode(doc, ctrl.c_str(), &got, &err)) << off << err.message;
    EXPECT_EQ(7u, got) << off;
    doc = std::string("{\"") + quote + "\":7}";
    EXPECT_EQ(-1, key_decode(doc, "k", &got, &err)) << off;
    EXPECT_NE(nullptr, strstr(err.message, "expected ':'")) << off << err.message;
  }
}

/* The buffer ends on the closing quote.
 * The buffer also ends inside the key.
 * An unterminated key is rejected. */
TEST(JsonAnn, LongKeyBufferEnd) {
  std::string name(300, 'a');
  std::string closed = std::string("{\"") + name + "\"";
  std::string open = std::string("{\"") + name;
  struct capn_dyn_error err;
  uint32_t got = 0;

  EXPECT_EQ(-1, key_decode(closed, name.c_str(), &got, &err));
  EXPECT_NE(nullptr, strstr(err.message, "expected ':'"));
  EXPECT_EQ(-1, key_decode(open, name.c_str(), &got, &err));
  EXPECT_NE(nullptr, strstr(err.message, "unterminated string"));
  open.push_back('}');
  EXPECT_EQ(-1, key_decode(open, name.c_str(), &got, &err));
  EXPECT_NE(nullptr, strstr(err.message, "unterminated string"));
}

/* A long plain text value is copied in one piece and round-trips.
 * A quote and an escape in that value stay intact.
 * A raw newline is kept and written back as \n. */
TEST(JsonAnn, LongTextValue) {
  struct capn_dyn_field f;
  struct capn_dyn_struct s;
  struct capn c;
  capn_ptr st;
  struct capn_dyn_error err;
  char *out;
  std::string body(300, 'a');
  std::string doc;
  std::string esc;

  body[40] = 'Z';
  zfield(&f, "t", CAPN_DYN_TEXT);
  zstruct(&s, "Note", 1, &f, 1);
  doc = std::string("{\"t\":\"") + body + "\"}";
  capn_init_malloc(&c);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&s, doc.data(), doc.size(), capn_root(&c).seg, &st, &err));
  out = capn_dyn_to_json(&s, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(doc, out);
  free(out);
  capn_free(&c);

  esc = std::string(40, 'b') + "\\\"\\\\" + std::string(40, 'c');
  doc = std::string("{\"t\":\"") + esc + "\"}";
  capn_init_malloc(&c);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&s, doc.data(), doc.size(), capn_root(&c).seg, &st, &err))
      << err.message;
  out = capn_dyn_to_json(&s, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(doc, std::string(out));
  free(out);
  capn_free(&c);

  doc = std::string("{\"t\":\"") + std::string(40, 'a') + "\n\"}";
  capn_init_malloc(&c);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&s, doc.data(), doc.size(), capn_root(&c).seg, &st, &err))
      << err.message;
  out = capn_dyn_to_json(&s, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(std::string("{\"t\":\"") + std::string(40, 'a') + "\\n\"}", std::string(out));
  free(out);
  capn_free(&c);
}

/* A plain value from 257 to 1024 bytes round-trips.
 * The copy runs when 257 bytes remain and the next 32 bytes are plain. */
static int value_decode(const std::string &doc, std::string *got, struct capn_dyn_error *err)
{
  struct capn_dyn_field f;
  struct capn_dyn_struct s;
  struct capn c;
  capn_ptr st;
  int rc;

  zfield(&f, "t", CAPN_DYN_TEXT);
  zstruct(&s, "Note", 1, &f, 1);
  capn_init_malloc(&c);
  memset(err, 0, sizeof *err);
  rc = capn_dyn_from_json(&s, doc.data(), doc.size(), capn_root(&c).seg, &st, err);
  if (rc == 0) {
    capn_text tx = capn_get_text(st, 0, (capn_text){0, NULL, NULL});
    if (tx.str != NULL)
      *got = std::string(tx.str, tx.len);
  }
  capn_free(&c);
  return rc;
}

TEST(JsonAnn, LongPlainValue) {
  const int lens[] = {257, 258, 300, 511, 512, 1023, 1024};
  size_t i;

  for (i = 0; i < sizeof lens / sizeof lens[0]; i++) {
    std::string body(lens[i], 'a');
    std::string doc = std::string("{\"t\":\"") + body + "\"}";
    struct capn_dyn_error err;
    std::string got;

    EXPECT_EQ(0, value_decode(doc, &got, &err)) << lens[i] << err.message;
    EXPECT_EQ(body, got) << lens[i];
  }
}

/* A quote, an escape, or a control in a value sits at 31, 32, and 33.
 * The same three sit in the last 8 bytes.
 * A raw newline stays in the value.
 * Cap'n Proto C++ 1.6.1 JsonCodec keeps it too. */
TEST(JsonAnn, LongValueStops) {
  const int offs[] = {31, 32, 33, 292, 293, 294, 295, 296, 297, 298, 299};
  size_t i;

  for (i = 0; i < sizeof offs / sizeof offs[0]; i++) {
    int off = offs[i];
    std::string plain(300, 'a');
    std::string esc = plain;
    std::string ctrl = plain;
    std::string quote = plain;
    struct capn_dyn_error err;
    std::string got;
    std::string doc;

    esc.replace((size_t)off, 1, "\\\\");
    ctrl[(size_t)off] = '\n';
    quote[(size_t)off] = '"';
    plain[(size_t)off] = '\\';
    doc = std::string("{\"t\":\"") + esc + "\"}";
    EXPECT_EQ(0, value_decode(doc, &got, &err)) << off << err.message;
    EXPECT_EQ(plain, got) << off;
    doc = std::string("{\"t\":\"") + ctrl + "\"}";
    EXPECT_EQ(0, value_decode(doc, &got, &err)) << off << err.message;
    EXPECT_EQ(ctrl, got) << off;
    doc = std::string("{\"t\":\"") + quote + "\"}";
    EXPECT_EQ(-1, value_decode(doc, &got, &err)) << off << err.message;
  }
}

/* \\u escapes and non-ASCII text match JsonCodec in C++ 1.4.0.
 * A surrogate pair is two CESU-8 sequences.
 * The same bytes sit at 31, 32, 33, and in the last 8 bytes. */
TEST(JsonAnn, UnicodeEscapeRoundTrip) {
  struct capn_dyn_field f;
  struct capn_dyn_struct s;
  const int offs[] = {31, 32, 33, 292, 293, 294, 295, 296, 297, 298, 299};
  const unsigned char cesu[] = {0xed, 0xa0, 0xbd, 0xed, 0xb8, 0x80};
  size_t i;

  zfield(&f, "t", CAPN_DYN_TEXT);
  zstruct(&s, "TextBox", 1, &f, 1);

  {
    struct capn_dyn_error err;
    std::string got;
    EXPECT_EQ(0, value_decode("{\"t\":\"\\u0041\"}", &got, &err)) << err.message;
    EXPECT_EQ(std::string("A"), got);
    EXPECT_EQ(0, value_decode("{\"t\":\"\\u00A9\"}", &got, &err)) << err.message;
    EXPECT_EQ(std::string("\xc2\xa9", 2), got);
    EXPECT_EQ(0, value_decode("{\"t\":\"\xc2\xa9\"}", &got, &err)) << err.message;
    EXPECT_EQ(std::string("\xc2\xa9", 2), got);
    EXPECT_EQ(0, value_decode("{\"t\":\"a\\/b\"}", &got, &err)) << err.message;
    EXPECT_EQ(std::string("a/b"), got);
    EXPECT_EQ(0, value_decode("{\"t\":\"\\u0001\"}", &got, &err)) << err.message;
    EXPECT_EQ(std::string("\x01", 1), got);
    EXPECT_EQ(0, value_decode("{\"t\":\"\\uD83D\\uDE00\"}", &got, &err)) << err.message;
    EXPECT_EQ(std::string((const char *)cesu, 6), got);
  }

  {
    struct capn c;
    capn_ptr st;
    capn_text tx;
    char *out;
    const char *again = "{\"t\":\"\\u0001\"}";

    tx.str = "\x01";
    tx.len = 1;
    tx.seg = NULL;
    capn_init_malloc(&c);
    st = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_EQ(0, capn_set_text(st, 0, tx));
    out = capn_dyn_to_json(&s, st, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out);
    EXPECT_STREQ(again, out);
    free(out);
    capn_free(&c);
  }

  {
    struct capn c;
    capn_ptr st;
    capn_text tx;
    char *out;
    char raw[2] = {(char)0xc2, (char)0xa9};
    const char *again = "{\"t\":\"\xc2\xa9\"}";

    tx.str = raw;
    tx.len = 2;
    tx.seg = NULL;
    capn_init_malloc(&c);
    st = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_EQ(0, capn_set_text(st, 0, tx));
    out = capn_dyn_to_json(&s, st, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out);
    EXPECT_STREQ(again, out);
    free(out);
    capn_free(&c);
  }

  for (i = 0; i < sizeof offs / sizeof offs[0]; i++) {
    int off = offs[i];
    std::string body(300, 'a');
    std::string esc = std::string("{\"t\":\"") + body.substr(0, (size_t)off) +
                      "\\u00A9" + body.substr((size_t)off + 1) + "\"}";
    std::string raw = body;
    std::string doc;
    struct capn_dyn_error err;
    std::string got;
    std::string pair;

    raw.replace((size_t)off, 1, "\xc2\xa9");
    EXPECT_EQ(0, value_decode(esc, &got, &err)) << off << err.message;
    EXPECT_EQ(raw, got) << off;
    doc = std::string("{\"t\":\"") + raw + "\"}";
    EXPECT_EQ(0, value_decode(doc, &got, &err)) << off << err.message;
    EXPECT_EQ(raw, got) << off;
    pair = std::string("{\"t\":\"") + body.substr(0, (size_t)off) +
           "\\uD83D\\uDE00" + body.substr((size_t)off) + "\"}";
    EXPECT_EQ(0, value_decode(pair, &got, &err)) << off << err.message;
    EXPECT_EQ(body.substr(0, (size_t)off) + std::string((const char *)cesu, 6) +
                  body.substr((size_t)off),
              got)
        << off;
  }
}

/* The buffer ends on the value's closing quote.
 * The buffer also ends inside the value.
 * An unterminated value is rejected. */
TEST(JsonAnn, LongValueBufferEnd) {
  std::string body(300, 'a');
  std::string closed = std::string("{\"t\":\"") + body + "\"";
  std::string open = std::string("{\"t\":\"") + body;
  struct capn_dyn_error err;
  std::string got;

  EXPECT_EQ(-1, value_decode(closed, &got, &err));
  EXPECT_NE(nullptr, strstr(err.message, "expected ',' or '}'"));
  EXPECT_EQ(-1, value_decode(open, &got, &err));
  EXPECT_NE(nullptr, strstr(err.message, "unterminated string"));
  open.push_back('}');
  EXPECT_EQ(-1, value_decode(open, &got, &err));
  EXPECT_NE(nullptr, strstr(err.message, "unterminated string"));
}

static int ends_with(const char *s, const char *tail) {
  size_t ns = strlen(s);
  size_t nt = strlen(tail);

  if (ns < nt)
    return 0;
  return memcmp(s + ns - nt, tail, nt) == 0;
}

static void fname(char *dst, int i) {
  char rev[4];
  int n = 0;

  *dst++ = 'f';
  if (i == 0)
    rev[n++] = '0';
  while (i > 0 && n < 4) {
    rev[n++] = (char)('0' + i % 10);
    i /= 10;
  }
  while (n > 0)
    *dst++ = rev[--n];
  *dst = '\0';
}

/* A flatten prefix joined to the child name repeats a sibling key.
 * Annotated mode returns no document.
 * An out-of-bounds child makes 1.4.0 raise, so plain mode returns no document.
 * A real child stays nested. The child default is 9. */
TEST(JsonAnn, JoinedPrefixDuplicateIsRejected) {
  struct capn_dyn_field innerf, outerf[2];
  struct capn_dyn_struct inner, outer;
  struct capn c;
  capn_ptr root, kid;
  char *out;
  const char *pc = "{\"ab\":3,\"child\":{\"b\":9}}";
  const char *pp = "{\"ab\": 3, \"child\": {\"b\": 9}}";

  zfield(&innerf, "b", CAPN_DYN_INT32);
  innerf.default_bits = 9;
  zstruct(&inner, "Inner", 0, &innerf, 1);
  inner.data_words = 1;
  zfield(&outerf[0], "ab", CAPN_DYN_INT32);
  zfield(&outerf[1], "child", CAPN_DYN_STRUCT);
  outerf[1].type.st = &inner;
  outerf[1].json_flatten = 1;
  outerf[1].json_prefix = "a";
  zstruct(&outer, "Outer", 1, outerf, 2);
  outer.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 3);
  put_le64(root.data + 8, 0x0000000100000190ull);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, 0);
  EXPECT_EQ(nullptr, out);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  kid = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, kid.type);
  capn_write32(root, 0, 3);
  ASSERT_EQ(0, capn_setp(root, 0, kid));
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(pc, out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&outer, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(pp, out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A builder that flattens a pointer to itself.
 * 1.4.0 throws.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, BuilderFlattenCycleStaysBounded) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  f[1].json_flatten = 1;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  f[1].type.st = &node;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 3);
  ASSERT_EQ(0, capn_setp(root, 0, root));
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_NE(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_NE(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A names C, and C has a scalar, so the schema walk is finite.
 * The pointer aims at A's own bytes.
 * Compact writes {"a":7,"k":7} and charges 32.
 * Spaced writes {"a": 7, "k": 7} and charges 64.
 * decode_err is 0.
 * A cycle check that returns 1 while the schema walk is finite
 * drops both documents, and these two strings fail. */
TEST(JsonAnn, AcyclicSelfPointerFlattenMatchesDevelop) {
  struct capn_dyn_field af[2], cf;
  struct capn_dyn_struct A, C;
  struct capn c;
  capn_ptr root;
  char *out;

  zstruct(&C, "C", 0, &cf, 1);
  C.data_words = 1;
  zfield(&cf, "k", CAPN_DYN_UINT32);
  zfield(&af[0], "a", CAPN_DYN_UINT32);
  zfield(&af[1], "c", CAPN_DYN_STRUCT);
  af[1].type.st = &C;
  af[1].json_flatten = 1;
  zstruct(&A, "A", 1, af, 2);
  A.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 7));
  ASSERT_EQ(0, capn_setp(root, 0, root));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&A, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"a\":7,\"k\":7}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&A, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"a\": 7, \"k\": 7}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(64u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Node { k @0 :Int32; child @1 :Node $flatten }.
 * A null child writes {"k":1} and {"k": 1}.
 * traversal_used is 0 and decode_err is 0.
 * 1.4.0 writes those two documents. */
TEST(JsonAnn, SelfTypedFlattenNullChildMatches140) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* A distinct child stays a nested object.
 * Compact writes {"k":1,"child":{"k":2}} and charges 32.
 * Spaced writes {"k": 1, "child": {"k": 2}} and charges 64.
 * decode_err is 0. 1.4.0 writes those two documents. */
TEST(JsonAnn, SelfTypedFlattenDistinctChildMatches140) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root, kid;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  kid = capn_new_struct(root.seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(kid, 0, 2));
  ASSERT_EQ(0, capn_setp(root, 0, kid));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"child\":{\"k\":2}}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1, \"child\": {\"k\": 2}}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(64u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Three nodes in a line stay nested.
 * Compact writes {"k":1,"child":{"k":2,"child":{"k":3}}} and charges 64.
 * Spaced writes {"k": 1, "child": {"k": 2, "child": {"k": 3}}} and charges 128.
 * decode_err is 0. 1.4.0 writes those two documents. */
TEST(JsonAnn, SelfTypedFlattenDepth3Matches140) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr n1, n2, n3;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;

  capn_init_malloc(&c);
  n1 = capn_new_struct(capn_root(&c).seg, 8, 1);
  n2 = capn_new_struct(n1.seg, 8, 1);
  n3 = capn_new_struct(n1.seg, 8, 1);
  ASSERT_EQ(0, capn_write32(n1, 0, 1));
  ASSERT_EQ(0, capn_write32(n2, 0, 2));
  ASSERT_EQ(0, capn_write32(n3, 0, 3));
  ASSERT_EQ(0, capn_setp(n1, 0, n2));
  ASSERT_EQ(0, capn_setp(n2, 0, n3));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, n1, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"child\":{\"k\":2,\"child\":{\"k\":3}}}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(64u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, n1, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1, \"child\": {\"k\": 2, \"child\": {\"k\": 3}}}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(128u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* The child pointer aims at the node's own bytes.
 * Both forms return no document and decode_err is 1.
 * Compact charges 32. Spaced charges 64.
 * A schema check that returns before the read leaves the charge at 0. */
TEST(JsonAnn, SelfTypedFlattenSelfPointerMatches140) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_setp(root, 0, root));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(64u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Encode, decode, encode. The second document equals the first.
 * A null child stays null. k stays 1.
 * 1.4.0 decodes {"k":1} to that field on the nested schema. */
TEST(JsonAnn, SelfTypedFlattenNullChildRoundTrips) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn src, dst;
  struct capn_dyn_error err;
  capn_ptr root, back, child;
  char *out, *again;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  capn_init_malloc(&src);
  root = capn_new_struct(capn_root(&src).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1}", out);
  capn_init_malloc(&dst);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&node, out, strlen(out), capn_root(&dst).seg,
                                  &back, &err))
      << err.message;
  EXPECT_EQ(1u, capn_read32(back, 0));
  child = capn_getp(back, 0, 1);
  EXPECT_EQ(CAPN_NULL, child.type);
  again = capn_dyn_to_json(&node, back, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, again);
  EXPECT_STREQ(out, again);
  free(again);
  free(out);
  capn_free(&dst);
  capn_free(&src);
}

/* A distinct child decodes to k 2 and encodes back to the same text.
 * 1.4.0 decodes {"k":1,"child":{"k":2}} to those two fields. */
TEST(JsonAnn, SelfTypedFlattenDistinctChildRoundTrips) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn src, dst;
  struct capn_dyn_error err;
  capn_ptr root, kid, back, child;
  char *out, *again;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  capn_init_malloc(&src);
  root = capn_new_struct(capn_root(&src).seg, 8, 1);
  kid = capn_new_struct(root.seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(kid, 0, 2));
  ASSERT_EQ(0, capn_setp(root, 0, kid));
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"child\":{\"k\":2}}", out);
  capn_init_malloc(&dst);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&node, out, strlen(out), capn_root(&dst).seg,
                                  &back, &err))
      << err.message;
  EXPECT_EQ(1u, capn_read32(back, 0));
  child = capn_getp(back, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, child.type);
  EXPECT_EQ(2u, capn_read32(child, 0));
  again = capn_dyn_to_json(&node, back, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, again);
  EXPECT_STREQ(out, again);
  free(again);
  free(out);
  capn_free(&dst);
  capn_free(&src);
}

/* Depth 3 decodes to k 1, k 2, and k 3.
 * The second encode equals the first.
 * 1.4.0 decodes the nested document to those three fields. */
TEST(JsonAnn, SelfTypedFlattenDepth3RoundTrips) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn src, dst;
  struct capn_dyn_error err;
  capn_ptr n1, n2, n3, back, c2, c3;
  char *out, *again;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  /* The bit is 0 here, so the child stays a nested object. */
  f[1].json_flatten = 0;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  capn_init_malloc(&src);
  n1 = capn_new_struct(capn_root(&src).seg, 8, 1);
  n2 = capn_new_struct(n1.seg, 8, 1);
  n3 = capn_new_struct(n1.seg, 8, 1);
  ASSERT_EQ(0, capn_write32(n1, 0, 1));
  ASSERT_EQ(0, capn_write32(n2, 0, 2));
  ASSERT_EQ(0, capn_write32(n3, 0, 3));
  ASSERT_EQ(0, capn_setp(n1, 0, n2));
  ASSERT_EQ(0, capn_setp(n2, 0, n3));
  out = capn_dyn_to_json(&node, n1, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"child\":{\"k\":2,\"child\":{\"k\":3}}}", out);
  capn_init_malloc(&dst);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&node, out, strlen(out), capn_root(&dst).seg,
                                  &back, &err))
      << err.message;
  EXPECT_EQ(1u, capn_read32(back, 0));
  c2 = capn_getp(back, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, c2.type);
  EXPECT_EQ(2u, capn_read32(c2, 0));
  c3 = capn_getp(c2, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, c3.type);
  EXPECT_EQ(3u, capn_read32(c3, 0));
  again = capn_dyn_to_json(&node, back, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, again);
  EXPECT_STREQ(out, again);
  free(again);
  free(out);
  capn_free(&dst);
  capn_free(&src);
}

/* An empty struct has no fields and no pointers.
 * Both forms write {}. The charge is 0. decode_err is 0.
 * The base encoder writes that same document and charge. */
TEST(JsonAnn, EmptyStructEncodeMatchesDevelop) {
  struct capn_dyn_struct empty;
  struct capn c;
  capn_ptr root;
  char *out;
  int flags;

  zstruct(&empty, "E", 0, nullptr, 0);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 0);
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    c.traversal_used = 0;
    out = capn_dyn_to_json(&empty, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ("{}", out) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    EXPECT_EQ(0u, c.traversal_used) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Node { k @0 :Int32; child @1 :Node $flatten } with the bit set.
 * A null child writes {"k":1} and {"k": 1}, charge 0, decode_err 0.
 * A distinct child writes {"k":1,"k":2} and {"k": 1, "k": 2}.
 * Compact charges 32. Spaced charges 64. decode_err is 0.
 * A child pointer at the node's own bytes returns no document.
 * decode_err is 1. Compact charges 32. Spaced charges 32.
 * The call returns. */
TEST(JsonAnn, SelfTypedFlattenBitSetTerminates) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root, kid;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  f[1].json_flatten = 1;
  f[1].type.st = &node;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  kid = capn_new_struct(root.seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(kid, 0, 2));
  ASSERT_EQ(0, capn_setp(root, 0, kid));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"k\":2}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1, \"k\": 2}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(64u, c.traversal_used);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_setp(root, 0, root));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&node, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Hold.body is a generic parameter and json_flatten is set.
 * The brand binds that parameter to Inner.
 * Encode writes {"h":{"k":1}}.
 * Decode of {"h":{"body":{"k":1}}} leaves the inner pointer null.
 * A key scan on the unresolved parameter accepts "body" and sets k. */
TEST(JsonAnn, GenericFlattenUsesTheResolvedType) {
  struct capn_dyn_field innerf, body, hf;
  struct capn_dyn_struct inner, hold, use;
  struct capn_dyn_type bound;
  struct capn_dyn_scope sc;
  struct capn_dyn_brand br;
  struct capn src, dst;
  struct capn_dyn_error err;
  capn_ptr root, box, kid, back, got, innerp;
  char *out;
  const char *flat = "{\"h\":{\"k\":1}}";
  const char *nested = "{\"h\":{\"body\":{\"k\":1}}}";

  zfield(&innerf, "k", CAPN_DYN_INT32);
  zstruct(&inner, "Inner", 0, &innerf, 1);
  inner.data_words = 1;
  zfield(&body, "body", CAPN_DYN_PARAM);
  body.json_flatten = 1;
  zstruct(&hold, "Hold", 1, &body, 1);
  hold.id = 0xA11ull;
  body.type.scope_id = hold.id;
  body.type.index = 0;
  memset(&bound, 0, sizeof bound);
  bound.kind = CAPN_DYN_STRUCT;
  bound.st = &inner;
  memset(&sc, 0, sizeof sc);
  sc.scope_id = hold.id;
  sc.nparams = 1;
  sc.params = &bound;
  memset(&br, 0, sizeof br);
  br.nscopes = 1;
  br.scopes = &sc;
  zfield(&hf, "h", CAPN_DYN_STRUCT);
  hf.type.st = &hold;
  hf.type.brand = &br;
  zstruct(&use, "Use", 1, &hf, 1);

  capn_init_malloc(&src);
  root = capn_new_struct(capn_root(&src).seg, 0, 1);
  box = capn_new_struct(root.seg, 0, 1);
  kid = capn_new_struct(root.seg, 8, 0);
  ASSERT_EQ(0, capn_write32(kid, 0, 1));
  ASSERT_EQ(0, capn_setp(box, 0, kid));
  ASSERT_EQ(0, capn_setp(root, 0, box));
  out = capn_dyn_to_json(&use, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ(flat, out);

  capn_init_malloc(&dst);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&use, out, strlen(out), capn_root(&dst).seg,
                                  &back, &err))
      << err.message;
  got = capn_getp(back, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, got.type);
  innerp = capn_getp(got, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, innerp.type);
  EXPECT_EQ(1u, capn_read32(innerp, 0));
  capn_free(&dst);

  capn_init_malloc(&dst);
  memset(&err, 0, sizeof err);
  ASSERT_EQ(0, capn_dyn_from_json(&use, nested, strlen(nested),
                                  capn_root(&dst).seg, &back, &err))
      << err.message;
  got = capn_getp(back, 0, 1);
  ASSERT_EQ(CAPN_STRUCT, got.type);
  innerp = capn_getp(got, 0, 1);
  EXPECT_EQ(CAPN_NULL, innerp.type);
  free(out);
  capn_free(&dst);
  capn_free(&src);
}

/* OkParent is generated and its flatten bit is set.
 * The hand-built parent stores that same bit.
 * Both encoders write {"a":1,"b":2}.
 * Both decoders read a as 1 and b as 2, and the second encode matches. */
TEST(JsonAnn, HandBuiltAndGeneratedFlattenRoundTrip) {
  const struct capn_dyn_field *ga = field_of(&OkParent_dyn, "a");
  const struct capn_dyn_field *gc = field_of(&OkParent_dyn, "c");
  const struct capn_dyn_field *gb = field_of(gc->type.st, "b");
  struct capn_dyn_field kf, pf[2];
  struct capn_dyn_struct kid, parent;
  struct capn hg, hh, dg, dh;
  struct capn_dyn_error err;
  capn_ptr rg, rh, back;
  char *gen, *hand, *again;
  const struct capn_dyn_struct *schemas[2];
  struct capn *sessions[2];
  char *docs[2];
  int i;

  ASSERT_NE(nullptr, ga);
  ASSERT_NE(nullptr, gc);
  ASSERT_NE(nullptr, gb);
  ASSERT_EQ(1, gc->json_flatten);
  zfield(&kf, "b", CAPN_DYN_UINT32);
  kf.offset = gb->offset;
  zstruct(&kid, "Kid", gc->type.st->pointers, &kf, 1);
  kid.data_words = gc->type.st->data_words;
  kid.id = gc->type.st->id;
  zfield(&pf[0], "a", CAPN_DYN_UINT32);
  pf[0].offset = ga->offset;
  zfield(&pf[1], "c", CAPN_DYN_STRUCT);
  pf[1].offset = gc->offset;
  pf[1].json_flatten = gc->json_flatten;
  pf[1].type.st = &kid;
  zstruct(&parent, "Parent", OkParent_dyn.pointers, pf, 2);
  parent.data_words = OkParent_dyn.data_words;
  parent.id = OkParent_dyn.id;

  capn_init_malloc(&hg);
  rg = capn_new_struct(capn_root(&hg).seg, OkParent_dyn.data_words * 8,
                       OkParent_dyn.pointers);
  {
    capn_ptr child = capn_new_struct(rg.seg, gc->type.st->data_words * 8,
                                     gc->type.st->pointers);
    ASSERT_EQ(0, capn_dyn_set_bits(rg, ga, 1));
    ASSERT_EQ(0, capn_dyn_set_bits(child, gb, 2));
    ASSERT_EQ(0, capn_setp(rg, (int)gc->offset, child));
  }
  capn_init_malloc(&hh);
  rh = capn_new_struct(capn_root(&hh).seg, parent.data_words * 8, parent.pointers);
  {
    capn_ptr child = capn_new_struct(rh.seg, kid.data_words * 8, kid.pointers);
    ASSERT_EQ(0, capn_dyn_set_bits(rh, &pf[0], 1));
    ASSERT_EQ(0, capn_dyn_set_bits(child, &kf, 2));
    ASSERT_EQ(0, capn_setp(rh, (int)pf[1].offset, child));
  }
  gen = capn_dyn_to_json(&OkParent_dyn, rg, CAPN_DYN_COMPACT);
  hand = capn_dyn_to_json(&parent, rh, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, gen);
  ASSERT_NE(nullptr, hand);
  EXPECT_STREQ("{\"a\":1,\"b\":2}", gen);
  EXPECT_STREQ(gen, hand);

  schemas[0] = &OkParent_dyn;
  schemas[1] = &parent;
  docs[0] = gen;
  docs[1] = hand;
  capn_init_malloc(&dg);
  capn_init_malloc(&dh);
  sessions[0] = &dg;
  sessions[1] = &dh;
  for (i = 0; i < 2; i++) {
    const struct capn_dyn_field *a = field_of(schemas[i], "a");
    const struct capn_dyn_field *c = field_of(schemas[i], "c");
    const struct capn_dyn_field *b = field_of(c->type.st, "b");
    capn_ptr child;

    memset(&err, 0, sizeof err);
    ASSERT_EQ(0, capn_dyn_from_json(schemas[i], docs[i], strlen(docs[i]),
                                    capn_root(sessions[i]).seg, &back, &err))
        << err.message;
    EXPECT_EQ(1u, capn_dyn_get_bits(back, a));
    child = capn_getp(back, (int)c->offset, 1);
    ASSERT_EQ(CAPN_STRUCT, child.type);
    EXPECT_EQ(2u, capn_dyn_get_bits(child, b));
    again = capn_dyn_to_json(schemas[i], back, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, again);
    EXPECT_STREQ(docs[i], again);
    free(again);
  }
  free(gen);
  free(hand);
  capn_free(&dg);
  capn_free(&dh);
  capn_free(&hg);
  capn_free(&hh);
}

/* Sixty-four fields plus one flattened field encode.
 * Three hundred fields plus that field encode too.
 * decode_err stays 0. */
TEST(JsonAnn, ManyFlattenedKeysStayInTheDocument) {
  const int ns[] = {64, 300};
  const int compact[] = {509, 2597};
  const int pretty[] = {638, 3198};
  const char *ctail[] = {"0,\"f62\":0,\"f63\":0,\"z\":7}",
                         "\"f298\":0,\"f299\":0,\"z\":7}"};
  const char *ptail[] = {"0, \"f62\": 0, \"f63\": 0, \"z\": 7}",
                         "\"f298\": 0, \"f299\": 0, \"z\": 7}"};
  int t;

  for (t = 0; t < 2; t++) {
    int n = ns[t];
    struct capn_dyn_field *fields;
    struct capn_dyn_field zf;
    struct capn_dyn_struct box, z;
    struct capn c;
    capn_ptr root, ch;
    char (*names)[8];
    char *out;
    int i;
    int words = (n * 4 + 7) / 8;

    names = (char (*)[8]) calloc((size_t)n, 8);
    fields = (struct capn_dyn_field *) calloc((size_t)n + 1, sizeof *fields);
    ASSERT_NE(nullptr, names);
    ASSERT_NE(nullptr, fields);
    zfield(&zf, "z", CAPN_DYN_UINT32);
    zstruct(&z, "Z", 0, &zf, 1);
    z.data_words = 1;
    for (i = 0; i < n; i++) {
      fname(names[i], i);
      fields[i].name = names[i];
      fields[i].type.kind = CAPN_DYN_UINT32;
      fields[i].discriminant = CAPN_DYN_NO_DISCRIMINANT;
      fields[i].offset = (uint32_t)i;
    }
    fields[n].name = "child";
    fields[n].type.kind = CAPN_DYN_STRUCT;
    fields[n].type.st = &z;
    fields[n].discriminant = CAPN_DYN_NO_DISCRIMINANT;
    fields[n].json_flatten = 1;
    zstruct(&box, "Many", 1, fields, n + 1);
    box.data_words = (uint16_t)words;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, words * 8, 1);
    ch = capn_new_struct(root.seg, 8, 0);
    ASSERT_NE(CAPN_NULL, root.type);
    ASSERT_NE(CAPN_NULL, ch.type);
    capn_write32(ch, 0, 7);
    ASSERT_EQ(0, capn_setp(root, 0, ch));
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << n;
    EXPECT_EQ(compact[t], (int)strlen(out)) << n;
    EXPECT_TRUE(ends_with(out, ctail[t])) << out + strlen(out) - 32;
    EXPECT_EQ(0, c.decode_err) << n;
    free(out);
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, root, 0);
    ASSERT_NE(nullptr, out) << n;
    EXPECT_EQ(pretty[t], (int)strlen(out)) << n;
    EXPECT_TRUE(ends_with(out, ptail[t])) << n;
    EXPECT_EQ(0, c.decode_err) << n;
    free(out);
    capn_free(&c);
    free(fields);
    free(names);
  }
}

/* A nested flatten stores its joined key, then a later sibling is noted.
 * Compact and pretty both keep that sibling. */
TEST(JsonAnn, NestedFlattenSiblingKey) {
  struct capn_dyn_field leafk, midf[2], topf[2];
  struct capn_dyn_struct leaf, mid, top;
  struct capn c;
  capn_ptr root, midp, leafp;
  char *out;

  zfield(&leafk, "z", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &leafk, 1);
  leaf.data_words = 1;
  zfield(&midf[0], "inn", CAPN_DYN_STRUCT);
  midf[0].type.st = &leaf;
  midf[0].json_flatten = 1;
  midf[0].json_prefix = "in";
  zfield(&midf[1], "m", CAPN_DYN_UINT32);
  zstruct(&mid, "Mid", 1, midf, 2);
  mid.data_words = 1;
  zfield(&topf[0], "mid", CAPN_DYN_STRUCT);
  topf[0].type.st = &mid;
  topf[0].json_flatten = 1;
  topf[0].json_prefix = "pre";
  zfield(&topf[1], "tail", CAPN_DYN_UINT32);
  topf[1].offset = 0;
  zstruct(&top, "Top", 1, topf, 2);
  top.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  midp = capn_new_struct(root.seg, 8, 1);
  leafp = capn_new_struct(root.seg, 8, 0);
  capn_write32(leafp, 0, 6);
  capn_write32(midp, 0, 5);
  capn_write32(root, 0, 4);
  ASSERT_EQ(0, capn_setp(midp, 0, leafp));
  ASSERT_EQ(0, capn_setp(root, 0, midp));
  c.decode_err = 0;
  out = capn_dyn_to_json(&top, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"preinz\":6,\"prem\":5,\"tail\":4}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&top, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"preinz\": 6, \"prem\": 5, \"tail\": 4}", out);
  free(out);
  capn_free(&c);
}

/* A plain union arm that points at its parent makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1.
 * An unset first arm is omitted.
 * The next unset struct arm is null. */
TEST(JsonAnn, UnionArmCycleMatches140) {
  struct capn_dyn_field arms[2];
  struct capn_dyn_struct uni;
  struct capn c;
  struct capn_segment *seg;
  capn_ptr root;
  char buf[48];
  char *saved;
  char *out;

  zfield(&arms[0], "a", CAPN_DYN_STRUCT);
  arms[0].discriminant = 0;
  zfield(&arms[1], "b", CAPN_DYN_STRUCT);
  arms[1].discriminant = 1;
  arms[1].offset = 1;
  zstruct(&uni, "Uni", 2, arms, 2);
  uni.data_words = 1;
  uni.union_count = 2;
  arms[0].type.st = &uni;
  arms[1].type.st = &uni;

  capn_init_malloc(&c);
  seg = capn_root(&c).seg;
  saved = seg->data;
  memset(buf, 0, sizeof buf);
  put_le64(buf, 1ull << 48);
  put_le64(buf + 8, 0x0002000100000000ull);
  put_le64(buf + 16, 0);
  put_le64(buf + 24, 0x00020001fffffff8ull);
  put_le64(buf + 32, 0);
  seg->data = buf;
  seg->cap = sizeof buf;
  seg->len = sizeof buf;
  c.decode_err = 0;
  root = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  root = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  root = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  root = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&uni, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  seg->data = saved;
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 2);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write16(root, 0, 0);
  c.decode_err = 0;
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_write16(root, 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"b\":null}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&uni, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"b\": null}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

static uint32_t fnv1a(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s != '\0'; s++) {
    h ^= (unsigned char)*s;
    h *= 16777619u;
  }
  return h;
}

/* A builder struct that points at itself makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1.
 * An acyclic chain of seventy structs stops at the nesting limit. */
TEST(JsonAnn, BuilderSelfCycleStaysBounded) {
  struct capn_dyn_field f;
  struct capn_dyn_struct box;
  struct capn c;
  capn_ptr root, cur;
  char *out;
  int i;
  int flags[4];

  zfield(&f, "p", CAPN_DYN_STRUCT);
  zstruct(&box, "Box", 1, &f, 1);
  f.type.st = &box;
  flags[0] = CAPN_DYN_COMPACT;
  flags[1] = 0;
  flags[2] = CAPN_DYN_COMPACT | CAPN_DYN_PLAIN;
  flags[3] = CAPN_DYN_PLAIN;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_setp(root, 0, root));
  for (i = 0; i < 4; i++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, root, flags[i]);
    EXPECT_EQ(nullptr, out) << flags[i];
    EXPECT_EQ(1, c.decode_err) << flags[i];
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 1; i < 70; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(386, (int)strlen(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A wire struct that points at itself makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, WireSelfPointerPlainMatches140) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root, wire;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  f[1].json_flatten = 1;
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  f[1].type.st = &node;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 3);
  ASSERT_EQ(0, capn_setp(root, 0, root));
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&node, wire, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&node, wire, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&node, wire, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&node, wire, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* An unset text arm after the first member is null in plain mode.
 * A far text pointer on that arm is null and sets decode_err. */
TEST(JsonAnn, PlainNullTextArmIsNull) {
  struct capn_dyn_field arms[2];
  struct capn_dyn_struct hold;
  struct capn c;
  capn_ptr root;
  char *out;
  int i;

  zfield(&arms[0], "v", CAPN_DYN_VOID);
  arms[0].discriminant = 0;
  zfield(&arms[1], "t", CAPN_DYN_TEXT);
  arms[1].discriminant = 1;
  zstruct(&hold, "HoldText", 1, arms, 2);
  hold.data_words = 1;
  hold.union_count = 2;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write16(root, 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"t\":null}", out);
  EXPECT_EQ(10, (int)strlen(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"t\": null}", out);
  EXPECT_EQ(11, (int)strlen(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  arms[1].name = "t2";
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(root, 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"t2\":null}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  {
    struct capn_dyn_field only;
    struct capn_dyn_struct text_only;
    zfield(&only, "t", CAPN_DYN_TEXT);
    only.discriminant = 1;
    zstruct(&text_only, "TextOnly", 1, &only, 1);
    text_only.data_words = 1;
    text_only.union_count = 2;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    capn_write16(root, 0, 1);
    c.decode_err = 0;
    out = capn_dyn_to_json(&text_only, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
    ASSERT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\":null}", out);
    EXPECT_EQ(0, c.decode_err);
    free(out);
    capn_free(&c);
  }

  {
    struct capn_dyn_field many[7];
    struct capn_dyn_struct wide;
    for (i = 0; i < 7; i++) {
      zfield(&many[i], i == 6 ? "t2" : "v",
             i == 6 ? CAPN_DYN_TEXT : CAPN_DYN_VOID);
      many[i].discriminant = (uint32_t)i;
    }
    zstruct(&wide, "Arms", 1, many, 7);
    wide.data_words = 1;
    wide.union_count = 7;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    capn_write16(root, 0, 6);
    c.decode_err = 0;
    out = capn_dyn_to_json(&wide, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
    ASSERT_NE(nullptr, out);
    EXPECT_STREQ("{\"t2\":null}", out);
    EXPECT_EQ(0, c.decode_err);
    free(out);
    c.decode_err = 0;
    out = capn_dyn_to_json(&wide, root, CAPN_DYN_PLAIN);
    ASSERT_NE(nullptr, out);
    EXPECT_STREQ("{\"t2\": null}", out);
    EXPECT_EQ(0, c.decode_err);
    free(out);
    capn_free(&c);
  }

  arms[1].name = "t";
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(root, 0, 1);
  put_le64(root.data + 8, 2ull | (5ull << 32));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Two flattened fields that join to one name return no document.
 * A discriminator that repeats a field name does the same.
 * Plain mode leaves the discriminator out. */
TEST(JsonAnn, RepeatedAnnotatedNameReturnsNoDocument) {
  struct capn_dyn_field oneb, kids[2], fs[2];
  struct capn_dyn_struct one, two, disc;
  struct capn c;
  capn_ptr root, c1, c2;
  char *out;

  zfield(&oneb, "b", CAPN_DYN_INT32);
  zstruct(&one, "One", 0, &oneb, 1);
  one.data_words = 1;
  zfield(&kids[0], "c1", CAPN_DYN_STRUCT);
  kids[0].type.st = &one;
  kids[0].json_flatten = 1;
  kids[0].json_prefix = "a";
  zfield(&kids[1], "c2", CAPN_DYN_STRUCT);
  kids[1].type.st = &one;
  kids[1].json_flatten = 1;
  kids[1].json_prefix = "a";
  kids[1].offset = 1;
  zstruct(&two, "TwoKids", 2, kids, 2);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  c1 = capn_new_struct(root.seg, 8, 0);
  c2 = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, c1.type);
  capn_write32(c1, 0, 9);
  capn_write32(c2, 0, 4);
  ASSERT_EQ(0, capn_setp(root, 0, c1));
  ASSERT_EQ(0, capn_setp(root, 1, c2));
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"c1\":{\"b\":9},\"c2\":{\"b\":4}}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&fs[0], "ab", CAPN_DYN_INT32);
  fs[0].offset = 1;
  zfield(&fs[1], "a", CAPN_DYN_INT32);
  fs[1].discriminant = 0;
  fs[1].offset = 2;
  zstruct(&disc, "DiscHit", 0, fs, 2);
  disc.data_words = 2;
  disc.union_count = 1;
  disc.json_has_disc = 1;
  disc.json_disc_name = "ab";

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 16, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write16(root, 0, 0);
  capn_write32(root, 4, 3);
  capn_write32(root, 8, 8);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"ab\":3,\"a\":8}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"ab\": 3, \"a\": 8}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  c1 = capn_new_struct(root.seg, 8, 0);
  c2 = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_setp(root, 0, c1));
  ASSERT_EQ(0, capn_setp(root, 1, c2));
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  c1 = capn_new_struct(root.seg, 8, 0);
  c2 = capn_new_struct(root.seg, 8, 0);
  ASSERT_EQ(0, capn_setp(root, 0, c1));
  ASSERT_EQ(0, capn_setp(root, 1, c2));
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A set text on the first union member is written in every mode.
 * An unset first member is omitted.
 * A later unset text arm is null in plain mode. */
TEST(JsonAnn, FirstTextArmIsKeptWhenSet) {
  struct capn_dyn_field arms[2];
  struct capn_dyn_struct hold;
  struct capn c;
  capn_ptr root;
  capn_text tx;
  char *out;
  int mode;

  zfield(&arms[0], "t", CAPN_DYN_TEXT);
  arms[0].discriminant = 0;
  zfield(&arms[1], "u", CAPN_DYN_TEXT);
  arms[1].discriminant = 1;
  zstruct(&hold, "HoldText", 1, arms, 2);
  hold.data_words = 1;
  hold.union_count = 2;

  tx.str = "hi";
  tx.len = 2;
  tx.seg = NULL;
  for (mode = 0; mode < 4; mode++) {
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    ASSERT_NE(CAPN_NULL, root.type);
    capn_write16(root, 0, 0);
    ASSERT_EQ(0, capn_set_text(root, 0, tx));
    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, mode);
    ASSERT_NE(nullptr, out) << mode;
    EXPECT_STREQ(mode & CAPN_DYN_COMPACT ? "{\"t\":\"hi\"}" : "{\"t\": \"hi\"}", out) << mode;
    EXPECT_EQ(0, c.decode_err) << mode;
    free(out);
    capn_free(&c);
  }

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(root, 0, 0);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(root, 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"u\":null}", out);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"u\": null}", out);
  free(out);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(root, 0, 1);
  ASSERT_EQ(0, capn_set_text(root, 0, tx));
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"u\":\"hi\"}", out);
  free(out);
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"u\": \"hi\"}", out);
  free(out);
  capn_free(&c);
}

/* Plain mode writes the field name.
 * Annotated mode treats the shared name as a collision. */
TEST(JsonAnn, PlainIgnoresValueName) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct disc;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&fs[0], "ab", CAPN_DYN_INT32);
  fs[0].offset = 1;
  zfield(&fs[1], "a", CAPN_DYN_INT32);
  fs[1].discriminant = 0;
  fs[1].offset = 2;
  fs[1].json_name = "ab";
  zstruct(&disc, "ValueHit", 0, fs, 2);
  disc.data_words = 2;
  disc.union_count = 1;
  disc.json_disc_value = "ab";

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 16, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write16(root, 0, 0);
  capn_write32(root, 4, 3);
  capn_write32(root, 8, 4);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"ab\":3,\"a\":4}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"ab\": 3, \"a\": 4}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* An unset flattened child of the same type writes the scalar.
 * Compact writes {"k":3}. decode_err is 0.
 * A schema that can cycle stays readable. */
TEST(JsonAnn, UnsetFlattenedSelfWritesTheScalar) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "child", CAPN_DYN_STRUCT);
  fs[1].offset = 0;
  fs[1].json_flatten = 1;
  zstruct(&node, "Node", 1, fs, 2);
  fs[1].type.st = &node;
  node.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 3);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":3}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A self-pointer makes 1.4.0 throw.
 * The encode returns no document and decode_err is 1. */
TEST(JsonAnn, DepthCutWritesTheZeroStruct) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "child", CAPN_DYN_STRUCT);
  fs[1].offset = 0;
  zstruct(&node, "Node", 1, fs, 2);
  fs[1].type.st = &node;
  node.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 3);
  ASSERT_EQ(0, capn_setp(root, 0, root));
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&node, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A self-pointer in a struct wider than 4096 bytes makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, WideStructEncodesPastFourKilobytes) {
  static struct capn_dyn_field fs[1024];
  static char names[1023][8];
  struct capn_dyn_struct wide;
  struct capn c;
  capn_ptr root;
  char *out;
  int i;

  for (i = 0; i < 1023; i++) {
    snprintf(names[i], sizeof names[i], "f%d", i);
    zfield(&fs[i], names[i], CAPN_DYN_UINT32);
    fs[i].offset = (uint32_t)i;
  }
  zfield(&fs[1023], "p", CAPN_DYN_STRUCT);
  zstruct(&wide, "Wide", 1024, fs, 1024);
  fs[1023].type.st = &wide;
  wide.data_words = 512;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 4096, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_setp(root, 0, root));
  c.decode_err = 0;
  out = capn_dyn_to_json(&wide, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wide, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wide, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wide, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A builder list element that points at itself makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1.
 * A wire read of that list does too. */
TEST(JsonAnn, BuilderListCycleMatches140) {
  struct capn_dyn_field ef[2], wf;
  struct capn_dyn_struct elem, wrap;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr root, list, el, wire;
  char *out;
  int flags;

  zfield(&ef[0], "k", CAPN_DYN_INT32);
  zfield(&ef[1], "p", CAPN_DYN_STRUCT);
  zstruct(&elem, "Elem", 1, ef, 2);
  elem.data_words = 1;
  ef[1].type.st = &elem;
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &elem;
  zfield(&wf, "xs", CAPN_DYN_LIST);
  wf.type.elem = &et;
  zstruct(&wrap, "Wrap", 1, &wf, 1);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  list = capn_new_struct_list(root.seg, 1, 8, 1);
  el = capn_getp(list, 0, 0);
  ASSERT_NE(CAPN_NULL, el.type);
  capn_write32(el, 0, 9);
  *(uint64_t *)(el.data + 8) =
      capn_flip64(0xfffffff8ull | (1ull << 32) | (1ull << 48));
  ASSERT_EQ(0, capn_setp(root, 0, list));
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&wrap, root, flags);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_set_root(&c, root);
  wire = capn_getp(capn_root(&c), 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wrap, wire, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A builder Side that points back through a flattened Hop makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, BuilderFlattenCycleMatches140) {
  struct capn_dyn_field sf[2], hf[2];
  struct capn_dyn_struct side, hop;
  struct capn c;
  capn_ptr root, hopp, wire;
  char *out;

  zfield(&sf[0], "k", CAPN_DYN_INT32);
  zfield(&sf[1], "hop", CAPN_DYN_STRUCT);
  zfield(&hf[0], "m", CAPN_DYN_INT32);
  zfield(&hf[1], "back", CAPN_DYN_STRUCT);
  zstruct(&hop, "Hop", 1, hf, 2);
  hop.data_words = 1;
  zstruct(&side, "Side", 1, sf, 2);
  side.data_words = 1;
  sf[1].type.st = &hop;
  sf[1].json_flatten = 1;
  hf[1].type.st = &side;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  hopp = capn_new_struct(root.seg, 8, 1);
  capn_write32(root, 0, 4);
  capn_write32(hopp, 0, 5);
  ASSERT_EQ(0, capn_setp(hopp, 0, root));
  ASSERT_EQ(0, capn_setp(root, 0, hopp));

  c.decode_err = 0;
  out = capn_dyn_to_json(&side, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&side, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&side, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&side, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);

  capn_set_root(&c, root);
  wire = capn_getp(capn_root(&c), 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&side, wire, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A struct arm that points at its parent makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, NullStructArmWritesDefaultFields) {
  struct capn_dyn_field af, hf[6];
  struct capn_dyn_struct arm, hold;
  const char *names[4] = {"s", "t", "u", "v"};
  int d;

  zfield(&af, "x", CAPN_DYN_INT32);
  zstruct(&arm, "Arm", 0, &af, 1);
  arm.data_words = 1;
  zfield(&hf[0], "k", CAPN_DYN_INT32);
  for (d = 0; d < 4; d++) {
    zfield(&hf[1 + d], names[d], CAPN_DYN_STRUCT);
    hf[1 + d].type.st = &arm;
    hf[1 + d].discriminant = (uint16_t)d;
  }
  zfield(&hf[5], "nxt", CAPN_DYN_STRUCT);
  hf[5].offset = 1;
  hf[5].type.st = &hold;
  zstruct(&hold, "HoldU", 2, hf, 6);
  hold.data_words = 1;
  hold.union_count = 4;
  hold.union_offset = 2;

  for (d = 0; d < 4; d++) {
    struct capn c;
    capn_ptr root, wire;
    char *out;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 2);
    capn_write32(root, 0, 9);
    capn_write16(root, 4, (uint16_t)d);
    ASSERT_EQ(0, capn_setp(root, 1, root));

    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, out) << d;
    EXPECT_EQ(1, c.decode_err) << d;
    free(out);

    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, 0);
    EXPECT_EQ(nullptr, out) << d;
    EXPECT_EQ(1, c.decode_err) << d;
    free(out);

    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
    EXPECT_EQ(nullptr, out) << d;
    EXPECT_EQ(1, c.decode_err) << d;
    free(out);

    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
    EXPECT_EQ(nullptr, out) << d;
    EXPECT_EQ(1, c.decode_err) << d;
    free(out);

    capn_set_root(&c, root);
    wire = capn_getp(capn_root(&c), 0, 1);
    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, wire, CAPN_DYN_COMPACT);
    EXPECT_EQ(nullptr, out) << d;
    EXPECT_EQ(1, c.decode_err) << d;
    free(out);
    capn_free(&c);
  }
}

/* A builder cycle makes 1.4.0 throw.
 * Length 64 is on the live path, so the encode returns no document.
 * Length 65 and 70 stop at the nesting limit and keep the base prefix.
 * decode_err is 1. */
TEST(JsonAnn, BuilderCycleStopsOnTheWireBudget) {
  struct capn_dyn_field bf;
  struct capn_dyn_struct box;
  const int ns[3] = {64, 65, 70};
  int n;

  zfield(&bf, "p", CAPN_DYN_STRUCT);
  zstruct(&box, "Box", 1, &bf, 1);
  bf.type.st = &box;

  for (n = 0; n < 3; n++) {
    struct capn c;
    capn_ptr root, cur;
    char *out;
    int i;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 1);
    cur = root;
    for (i = 1; i < ns[n]; i++) {
      capn_ptr nxt = capn_new_struct(cur.seg, 0, 1);
      ASSERT_EQ(0, capn_setp(cur, 0, nxt));
      cur = nxt;
    }
    ASSERT_EQ(0, capn_setp(cur, 0, root));
    {
      const int flags_list[] = {CAPN_DYN_COMPACT, 0, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN,
                               CAPN_DYN_PLAIN};
      int fi;

      for (fi = 0; fi < 4; fi++) {
        int pretty = (flags_list[fi] & CAPN_DYN_COMPACT) == 0;

        c.decode_err = 0;
        out = capn_dyn_to_json(&box, root, flags_list[fi]);
        if (ns[n] > 64) {
          ASSERT_NE(nullptr, out) << ns[n] << " " << flags_list[fi];
          EXPECT_EQ(pretty ? 450 : 386, (int)strlen(out)) << ns[n];
          EXPECT_EQ(pretty ? 2798791653u : 1042152997u, fnv1a(out)) << ns[n];
        } else
          EXPECT_EQ(nullptr, out) << ns[n];
        EXPECT_EQ(1, c.decode_err) << ns[n];
        free(out);
      }
    }
    capn_free(&c);
  }
}

/* Each struct lives in its own segment.
 * The cycle makes 1.4.0 throw.
 * The back edge sits past the nesting limit, so the encode keeps the base prefix.
 * decode_err is 1. */
TEST(JsonAnn, FarBuilderCycleStopsOnTheWireBudget) {
  struct capn_dyn_field bf;
  struct capn_dyn_struct box;
  struct capn c;
  capn_ptr boxes[66];
  char *out;
  int i;

  zfield(&bf, "p", CAPN_DYN_STRUCT);
  zstruct(&box, "Box", 1, &bf, 1);
  bf.type.st = &box;
  capn_init_malloc(&c);
  for (i = 0; i < 66; i++) {
    struct capn_segment *seg = tight_seg(NULL, 0, 64);
    ASSERT_NE(nullptr, seg);
    capn_append_segment(&c, seg);
    boxes[i] = capn_new_struct(seg, 0, 1);
    ASSERT_NE(CAPN_NULL, boxes[i].type);
  }
  for (i = 0; i < 65; i++)
    ASSERT_EQ(0, capn_setp(boxes[i], 0, boxes[i + 1]));
  ASSERT_EQ(0, capn_setp(boxes[65], 0, boxes[0]));
  {
    const int flags_list[] = {CAPN_DYN_COMPACT, 0, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN,
                             CAPN_DYN_PLAIN};
    int fi;

    for (fi = 0; fi < 4; fi++) {
      int pretty = (flags_list[fi] & CAPN_DYN_COMPACT) == 0;

      c.decode_err = 0;
      out = capn_dyn_to_json(&box, boxes[0], flags_list[fi]);
      ASSERT_NE(nullptr, out) << flags_list[fi];
      EXPECT_EQ(pretty ? 450 : 386, (int)strlen(out));
      EXPECT_EQ(pretty ? 2798791653u : 1042152997u, fnv1a(out));
      EXPECT_EQ(1, c.decode_err);
      free(out);
    }
  }
  capn_free(&c);
}

/* k runs from 1 through 80 and the last child returns to the root.
 * 1.4.0 throws.
 * The back edge sits past the nesting limit, so the encode keeps the base prefix.
 * decode_err is 1. */
TEST(JsonAnn, NodeBuilderCycleStopsOnTheWireBudget) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  struct capn c;
  capn_ptr root, cur;
  char *out;
  int i;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "child", CAPN_DYN_STRUCT);
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  f[1].type.st = &node;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 1);
  cur = root;
  for (i = 1; i < 80; i++) {
    capn_ptr nxt = capn_new_struct(cur.seg, 8, 1);
    capn_write32(nxt, 0, i + 1);
    ASSERT_EQ(0, capn_setp(cur, 0, nxt));
    cur = nxt;
  }
  ASSERT_EQ(0, capn_setp(cur, 0, root));
  {
    const int flags_list[] = {CAPN_DYN_COMPACT, 0, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN,
                             CAPN_DYN_PLAIN};
    int fi;

    for (fi = 0; fi < 4; fi++) {
      int pretty = (flags_list[fi] & CAPN_DYN_COMPACT) == 0;

      c.decode_err = 0;
      out = capn_dyn_to_json(&node, root, flags_list[fi]);
      ASSERT_NE(nullptr, out) << flags_list[fi];
      EXPECT_EQ(pretty ? 9214 : 1087, (int)strlen(out));
      EXPECT_EQ(pretty ? 1335608295u : 3328676827u, fnv1a(out));
      EXPECT_EQ(1, c.decode_err);
      free(out);
    }
  }
  capn_free(&c);
}

/* A list element whose pointer is its own list makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, LinkListBackEdgeMatches140) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr list, el;
  char *out;
  int flags;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;
  capn_init_malloc(&c);
  list = capn_new_struct_list(capn_root(&c).seg, 1, 8, 1);
  el = capn_getp(list, 0, 0);
  ASSERT_NE(CAPN_NULL, el.type);
  capn_write32(el, 0, 1);
  ASSERT_EQ(0, capn_setp(el, 0, list));
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&link, el, flags);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Two elements point at the list that contains them.
 * 1.4.0 throws on that 56-byte message.
 * Compact and pretty return no document and decode_err is 1. */
TEST(JsonAnn, TwoLinkElementsMatch140) {
  static const uint8_t msg[56] = {
      0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
      0x00, 0x27, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x01, 0x00,
      0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf5,
      0xff, 0xff, 0xff, 0x27, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0xed, 0xff, 0xff, 0xff, 0x27, 0x00, 0x00,
      0x00};
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr el;
  char *out;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;
  ASSERT_EQ(0, capn_init_mem(&c, msg, sizeof msg, 0));
  el = capn_getp(capn_getp(capn_root(&c), 0, 1), 0, 0);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, el, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, el, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, el, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, el, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* The root word names element 0 of the two-element list.
 * Both elements store k as 1 and point nxt at that list.
 * 1.4.0 throws.
 * Compact and pretty return no document and decode_err is 1. */
TEST(JsonAnn, TwoLinkRootMatches140) {
  static const uint8_t msg[56] = {
      0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
      0x00, 0x01, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x01, 0x00,
      0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf5,
      0xff, 0xff, 0xff, 0x27, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0xed, 0xff, 0xff, 0xff, 0x27, 0x00, 0x00,
      0x00};
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;
  ASSERT_EQ(0, capn_init_mem(&c, msg, sizeof msg, 0));
  root = capn_getp(capn_root(&c), 0, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A builder list of one element encodes the whole acyclic chain.
 * A wire read at the default depth makes 1.4.0 throw.
 * That read returns no document and decode_err is 1.
 * A wire read with a deep nesting limit encodes the chain. */
TEST(JsonAnn, ListChainBuilderMatches140) {
  struct capn_dyn_field pf;
  struct capn_dyn_struct box;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr root, cur, wire;
  char *out;
  int i;

  zfield(&pf, "p", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &box;
  pf.type.elem = &et;
  zstruct(&box, "LBox", 1, &pf, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 1; i < 70; i++) {
    capn_ptr lst = capn_new_struct_list(cur.seg, 1, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, lst));
    cur = capn_getp(lst, 0, 0);
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(258, (int)strlen(out));
  EXPECT_EQ(3225732069u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(290, (int)strlen(out));
  EXPECT_EQ(3502810341u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);

  ASSERT_EQ(0, capn_set_root(&c, root));
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, wire, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(256, (int)strlen(out));
  EXPECT_EQ(2958328197u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, wire, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(288, (int)strlen(out));
  EXPECT_EQ(4164106885u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, wire, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(256, (int)strlen(out));
  EXPECT_EQ(2958328197u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, wire, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(288, (int)strlen(out));
  EXPECT_EQ(4164106885u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  free(out);

  c.nesting_limit = 1000000;
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&box, wire, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(554, (int)strlen(out));
  EXPECT_EQ(4079581303u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Plain mode writes the unset text arm between the two integers.
 * Annotated mode writes the arm after the non-union fields. */
TEST(JsonAnn, PlainUnionArmKeepsItsIndex) {
  struct capn_dyn_field f[4];
  struct capn_dyn_struct mix;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "o", CAPN_DYN_VOID);
  f[1].discriminant = 0;
  zfield(&f[2], "t", CAPN_DYN_TEXT);
  f[2].discriminant = 1;
  zfield(&f[3], "z", CAPN_DYN_INT32);
  f[3].offset = 2;
  zstruct(&mix, "Mix", 1, f, 4);
  mix.data_words = 2;
  mix.union_count = 2;
  mix.union_offset = 2;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 16, 1);
  capn_write32(root, 0, 1);
  capn_write16(root, 4, 1);
  capn_write32(root, 8, 2);

  c.decode_err = 0;
  out = capn_dyn_to_json(&mix, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"t\":null,\"z\":2}", out);
  EXPECT_EQ(3770140836u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&mix, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1, \"t\": null, \"z\": 2}", out);
  EXPECT_EQ(3129206474u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&mix, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\":1,\"z\":2,\"t\":\"\"}", out);
  EXPECT_EQ(4039006531u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&mix, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1, \"z\": 2, \"t\": \"\"}", out);
  EXPECT_EQ(1382006757u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A later pointer, behind a real empty decoy, is part of the cycle.
 * Depth 64, 65, 70 and 80 make 1.4.0 throw.
 * Depth 64 is on the live path, so the encode returns no document.
 * Deeper rows stop at the nesting limit and keep the base prefix.
 * decode_err is 1. */
TEST(JsonAnn, Box2CycleStopsOnTheWireBudget) {
  struct capn_dyn_field df[2];
  struct capn_dyn_struct empty, box;
  const int ns[] = {64, 65, 70, 80};
  int n;

  zstruct(&empty, "Empty", 0, NULL, 0);
  empty.data_words = 1;
  zfield(&df[0], "decoy", CAPN_DYN_STRUCT);
  df[0].type.st = &empty;
  zfield(&df[1], "p", CAPN_DYN_STRUCT);
  df[1].offset = 1;
  df[1].type.st = &box;
  zstruct(&box, "Box2", 2, df, 2);

  for (n = 0; n < 4; n++) {
    struct capn c;
    capn_ptr *nodes;
    capn_ptr *decoys;
    char *out;
    int i, flags;

    nodes = (capn_ptr *)calloc((size_t)ns[n], sizeof *nodes);
    decoys = (capn_ptr *)calloc((size_t)ns[n], sizeof *decoys);
    ASSERT_NE(nullptr, nodes);
    ASSERT_NE(nullptr, decoys);
    capn_init_malloc(&c);
    for (i = 0; i < ns[n]; i++) {
      nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 2);
      decoys[i] = capn_new_struct(capn_root(&c).seg, 8, 0);
      ASSERT_EQ(0, capn_setp(nodes[i], 0, decoys[i]));
    }
    for (i = 0; i < ns[n] - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
    ASSERT_EQ(0, capn_setp(nodes[ns[n] - 1], 1, nodes[0]));
    for (flags = 0; flags < 4; flags++) {
      int pretty = (flags & CAPN_DYN_COMPACT) == 0;

      c.decode_err = 0;
      out = capn_dyn_to_json(&box, nodes[0], flags);
      if (ns[n] > 64) {
        ASSERT_NE(nullptr, out) << ns[n] << flags;
        EXPECT_EQ(pretty ? 8966 : 1090, (int)strlen(out)) << ns[n];
        EXPECT_EQ(pretty ? 1160413615u : 2763719013u, fnv1a(out)) << ns[n];
      } else
        EXPECT_EQ(nullptr, out) << ns[n] << flags;
      EXPECT_EQ(1, c.decode_err) << ns[n] << flags;
      free(out);
    }
    capn_free(&c);
    free(nodes);
    free(decoys);
  }
}

/* The cycle pointer sits in a group.
 * Depth 64, 65, 70 and 80 make 1.4.0 throw.
 * A builder at depth 64 is on the live path and returns no document.
 * A wire read, and every deeper row, keeps the base prefix.
 * decode_err is 1. */
TEST(JsonAnn, GroupCycleStopsOnTheWireBudget) {
  struct capn_dyn_field inner, grp;
  struct capn_dyn_struct g, box;
  const int ns[] = {64, 65, 70, 80};
  int n;

  zfield(&inner, "p", CAPN_DYN_STRUCT);
  inner.type.st = &box;
  zstruct(&g, "G", 1, &inner, 1);
  zfield(&grp, "g", CAPN_DYN_STRUCT);
  grp.is_group = 1;
  grp.type.st = &g;
  zstruct(&box, "Outer", 1, &grp, 1);

  for (n = 0; n < 4; n++) {
    struct capn c;
    capn_ptr *nodes;
    char *out;
    int i, flags;

    nodes = (capn_ptr *)calloc((size_t)ns[n], sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    capn_init_malloc(&c);
    for (i = 0; i < ns[n]; i++)
      nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 1);
    for (i = 0; i < ns[n] - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
    ASSERT_EQ(0, capn_setp(nodes[ns[n] - 1], 0, nodes[0]));
    for (flags = 0; flags < 4; flags++) {
      int pretty = (flags & CAPN_DYN_COMPACT) == 0;

      c.decode_err = 0;
      out = capn_dyn_to_json(&box, nodes[0], flags);
      if (ns[n] > 64) {
        ASSERT_NE(nullptr, out) << ns[n] << flags;
        EXPECT_EQ(pretty ? 905 : 776, (int)strlen(out)) << ns[n];
        EXPECT_EQ(pretty ? 2587877642u : 3953943288u, fnv1a(out)) << ns[n];
      } else
        EXPECT_EQ(nullptr, out) << ns[n] << flags;
      EXPECT_EQ(1, c.decode_err) << ns[n] << flags;
      free(out);
    }
    ASSERT_EQ(0, capn_set_root(&c, nodes[0]));
    for (flags = 0; flags < 4; flags++) {
      capn_ptr wire;
      int pretty = (flags & CAPN_DYN_COMPACT) == 0;

      c.traversal_used = 0;
      c.decode_err = 0;
      wire = capn_getp(capn_root(&c), 0, 1);
      out = capn_dyn_to_json(&box, wire, flags);
      ASSERT_NE(nullptr, out) << "wire " << ns[n] << flags;
      EXPECT_EQ(pretty ? 891 : 764, (int)strlen(out)) << ns[n];
      EXPECT_EQ(pretty ? 1773398165u : 1067642199u, fnv1a(out)) << ns[n];
      EXPECT_EQ(1, c.decode_err) << "wire " << ns[n] << flags;
      free(out);
    }
    capn_free(&c);
    free(nodes);
  }
}

/* Each list element points at itself.
 * 1.4.0 throws.
 * The encode returns no document and decode_err is 1. */
TEST(JsonAnn, ListElementsEachStopOnTheWireBudget) {
  struct capn_dyn_field ef[2], wf[2];
  struct capn_dyn_struct elem, wrap, empty;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr root, list, el;
  char *out;
  int i;

  zfield(&ef[0], "k", CAPN_DYN_INT32);
  zfield(&ef[1], "p", CAPN_DYN_STRUCT);
  ef[1].type.st = &elem;
  zstruct(&elem, "Elem", 1, ef, 2);
  elem.data_words = 1;
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &elem;
  zstruct(&empty, "Empty", 0, NULL, 0);
  empty.data_words = 1;
  zfield(&wf[0], "decoy", CAPN_DYN_STRUCT);
  wf[0].type.st = &empty;
  zfield(&wf[1], "xs", CAPN_DYN_LIST);
  wf[1].offset = 1;
  wf[1].type.elem = &et;
  zstruct(&wrap, "Wrap2", 2, wf, 2);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  ASSERT_EQ(0, capn_setp(root, 0, capn_new_struct(root.seg, 8, 0)));
  list = capn_new_struct_list(root.seg, 2, 8, 1);
  for (i = 0; i < 2; i++) {
    uint32_t b;
    uint64_t w;
    char *at;

    el = capn_getp(list, i, 0);
    ASSERT_NE(CAPN_NULL, el.type);
    capn_write32(el, 0, 9);
    at = el.data + 8;
    b = (uint32_t)((el.data - (at + 8)) / 8);
    w = (uint64_t)(b << 2) | (1ull << 32) | (1ull << 48);
    *(uint64_t *)at = capn_flip64(w);
  }
  ASSERT_EQ(0, capn_setp(root, 1, list));
  c.decode_err = 0;
  out = capn_dyn_to_json(&wrap, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wrap, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wrap, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&wrap, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* An acyclic flatten of a zero-size struct writes {}.
 * decode_err is 0. Compact and spaced traversal_used are 0. */
TEST(JsonAnn, ZeroSizeFlattenMatchesDevelop) {
  struct capn_dyn_field cf;
  struct capn_dyn_struct empty, hold;
  struct capn c;
  capn_ptr root, child;
  char *out;

  zstruct(&empty, "Empty", 0, NULL, 0);
  zfield(&cf, "c", CAPN_DYN_STRUCT);
  cf.type.st = &empty;
  cf.json_flatten = 1;
  zstruct(&hold, "Hold", 1, &cf, 1);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  child = capn_new_struct(root.seg, 0, 0);
  ASSERT_EQ(0, capn_setp(root, 0, child));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&hold, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Two flatten steps, both set, write {}.
 * decode_err is 0. Compact and spaced traversal_used are 16. */
TEST(JsonAnn, TwoLevelZeroSizeFlattenMatchesDevelop) {
  struct capn_dyn_field af, bf;
  struct capn_dyn_struct empty, mid, top;
  struct capn c;
  capn_ptr root, midp, child;
  char *out;

  zstruct(&empty, "Empty", 0, NULL, 0);
  zfield(&af, "a", CAPN_DYN_STRUCT);
  af.type.st = &empty;
  af.json_flatten = 1;
  zstruct(&mid, "Mid", 1, &af, 1);
  zfield(&bf, "b", CAPN_DYN_STRUCT);
  bf.type.st = &mid;
  bf.json_flatten = 1;
  zstruct(&top, "Top", 1, &bf, 1);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  midp = capn_new_struct(root.seg, 0, 1);
  child = capn_new_struct(root.seg, 0, 0);
  ASSERT_EQ(0, capn_setp(midp, 0, child));
  ASSERT_EQ(0, capn_setp(root, 0, midp));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&top, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(16u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&top, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(16u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Hold names itself, so the schema walk is on.
 * Slot 0 flattens a zero-size struct. Slot 1 names Hold.
 * Compact and spaced write {}. decode_err is 0. traversal_used is 0. */
TEST(JsonAnn, CyclicZeroSizeFlattenMatchesDevelop) {
  struct capn_dyn_field hf[2];
  struct capn_dyn_struct empty, hold;
  struct capn c;
  capn_ptr root, child;
  char *out;

  zstruct(&empty, "Empty", 0, NULL, 0);
  zfield(&hf[0], "c", CAPN_DYN_STRUCT);
  hf[0].type.st = &empty;
  hf[0].json_flatten = 1;
  hf[0].offset = 0;
  zfield(&hf[1], "next", CAPN_DYN_STRUCT);
  hf[1].type.st = &hold;
  hf[1].offset = 1;
  zstruct(&hold, "Hold", 2, hf, 2);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  child = capn_new_struct(root.seg, 0, 0);
  ASSERT_EQ(0, capn_setp(root, 0, child));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&hold, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(0u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* Top and Mid each name themselves, so the schema walk is on.
 * Both flatten steps are set. Compact and spaced write {}.
 * decode_err is 0. traversal_used is 32. */
TEST(JsonAnn, CyclicTwoLevelZeroSizeFlattenMatchesDevelop) {
  struct capn_dyn_field mf[2], tf[2];
  struct capn_dyn_struct empty, mid, top;
  struct capn c;
  capn_ptr root, midp, child;
  char *out;

  zstruct(&empty, "Empty", 0, NULL, 0);
  zfield(&mf[0], "a", CAPN_DYN_STRUCT);
  mf[0].type.st = &empty;
  mf[0].json_flatten = 1;
  mf[0].offset = 0;
  zfield(&mf[1], "again", CAPN_DYN_STRUCT);
  mf[1].type.st = &mid;
  mf[1].offset = 1;
  zstruct(&mid, "Mid", 2, mf, 2);
  zfield(&tf[0], "b", CAPN_DYN_STRUCT);
  tf[0].type.st = &mid;
  tf[0].json_flatten = 1;
  tf[0].offset = 0;
  zfield(&tf[1], "more", CAPN_DYN_STRUCT);
  tf[1].type.st = &top;
  tf[1].offset = 1;
  zstruct(&top, "Top", 2, tf, 2);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  midp = capn_new_struct(root.seg, 0, 2);
  child = capn_new_struct(root.seg, 0, 0);
  ASSERT_EQ(0, capn_setp(midp, 0, child));
  ASSERT_EQ(0, capn_setp(root, 0, midp));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&top, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&top, root, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_EQ(32u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* The pointer word sits at the start of the segment.
 * A plain count at nesting 0 leaves the field count at 0 and sets union_cut.
 * The fill reads that word again. Spaced traversal_used is 32.
 * A count that skips the fill leaves the charge at 16.
 * The charge check stops the test before the integer encode.
 * A struct with a set integer writes that integer. */
TEST(JsonAnn, PlainCutFillChargesTheArm) {
  struct capn_dyn_field uf[2], kf;
  struct capn_dyn_struct inner, u, box;
  struct capn c;
  capn_ptr root, st, top;
  char *out;
  uint64_t word = 1;

  zstruct(&inner, "Inner", 0, NULL, 0);
  inner.data_words = 1;
  zfield(&uf[0], "a", CAPN_DYN_STRUCT);
  uf[0].discriminant = 0;
  uf[0].type.st = &inner;
  zfield(&uf[1], "b", CAPN_DYN_STRUCT);
  uf[1].discriminant = 1;
  uf[1].type.st = &inner;
  zstruct(&u, "U", 1, uf, 2);
  u.data_words = 0;
  u.union_count = 2;
  u.union_offset = 0;

  capn_init_malloc(&c);
  root = capn_root(&c);
  memcpy(root.seg->data, &word, sizeof word);
  memset(&st, 0, sizeof st);
  st.type = CAPN_STRUCT;
  st.seg = root.seg;
  st.data = root.seg->data;
  st.datasz = 0;
  st.ptrs = 1;
  st.nesting_valid = 1;
  st.nesting = 0;
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&u, st, CAPN_DYN_PLAIN);
  ASSERT_EQ(nullptr, out);
  ASSERT_EQ(1, c.decode_err);
  ASSERT_EQ(32u, c.traversal_used);
  free(out);

  zfield(&kf, "k", CAPN_DYN_INT32);
  zstruct(&box, "Box", 0, &kf, 1);
  box.data_words = 1;
  top = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_EQ(0, capn_write32(top, 0, 1));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&box, top, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"k\": 1}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Develop charges 16 bytes for each pointer word a read touches.
 * The count reads the union, the union's self-pointer, and the group's child: 48.
 * The union fill reads the union and the self-pointer again: 32.
 * The sum is 80.
 * The group count is 0, so that fill is skipped.
 * Filling the group would read the child a second time and the sum would be 96.
 * Develop's process faults on this message, so the sum is the charge rule above.
 * The document is absent and decode_err is 1. */
TEST(JsonAnn, CutThenEmptyFlattenKeepsTheCountCharge) {
  struct capn_dyn_field gf, uf[2], rf[2];
  struct capn_dyn_struct inner, group, u, root;
  struct capn c;
  capn_ptr node, top, child;
  char *out;

  zstruct(&inner, "Inner", 0, NULL, 0);
  inner.data_words = 1;
  zfield(&gf, "p", CAPN_DYN_STRUCT);
  gf.type.st = &inner;
  gf.json_flatten = 1;
  zstruct(&group, "Group", 1, &gf, 1);

  zfield(&uf[0], "a", CAPN_DYN_STRUCT);
  uf[0].discriminant = 0;
  uf[0].type.st = &u;
  zfield(&uf[1], "b", CAPN_DYN_STRUCT);
  uf[1].discriminant = 1;
  uf[1].type.st = &u;
  zstruct(&u, "U2", 1, uf, 2);
  u.data_words = 1;
  u.union_count = 2;
  u.union_offset = 0;

  zfield(&rf[0], "g", CAPN_DYN_STRUCT);
  rf[0].is_group = 1;
  rf[0].type.st = &group;
  zfield(&rf[1], "u", CAPN_DYN_STRUCT);
  rf[1].offset = 1;
  rf[1].type.st = &u;
  rf[1].json_flatten = 1;
  zstruct(&root, "Root", 2, rf, 2);

  capn_init_malloc(&c);
  c.nesting_limit = 1;
  node = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write16(node, 0, 1);
  ASSERT_EQ(0, capn_setp(node, 0, node));
  top = capn_new_struct(capn_root(&c).seg, 0, 2);
  child = capn_new_struct(top.seg, 8, 0);
  ASSERT_EQ(0, capn_setp(top, 0, child));
  ASSERT_EQ(0, capn_setp(top, 1, node));
  c.decode_err = 0;
  c.traversal_used = 0;
  out = capn_dyn_to_json(&root, top, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(80u, c.traversal_used);
  free(out);
  capn_free(&c);
}

/* A decoy union of 70 nodes returns no document.
 * decode_err is 1.
 * Compact traversal_used is 3072 and spaced traversal_used is 6144.
 * A cycle and an open chain report those charges.
 * The base encoder runs off the stack on this message. */
TEST(JsonAnn, DecoyUnionCycleEnds) {
  struct capn_dyn_field f[3];
  struct capn_dyn_struct u, empty;
  struct capn c;
  capn_ptr nodes[70];
  char *out;
  int i;

  zstruct(&empty, "Empty", 0, NULL, 0);
  empty.data_words = 1;
  zfield(&f[0], "decoy", CAPN_DYN_STRUCT);
  f[0].type.st = &empty;
  zfield(&f[1], "a", CAPN_DYN_STRUCT);
  f[1].discriminant = 0;
  f[1].offset = 1;
  f[1].type.st = &u;
  zfield(&f[2], "b", CAPN_DYN_STRUCT);
  f[2].discriminant = 1;
  f[2].offset = 2;
  f[2].type.st = &u;
  zstruct(&u, "U2", 3, f, 3);
  u.data_words = 1;
  u.union_count = 2;
  u.union_offset = 0;

  capn_init_malloc(&c);
  for (i = 0; i < 70; i++) {
    nodes[i] = capn_new_struct(capn_root(&c).seg, 8, 3);
    capn_write16(nodes[i], 0, 1);
    ASSERT_EQ(0, capn_setp(nodes[i], 0, capn_new_struct(nodes[i].seg, 8, 0)));
  }
  for (i = 0; i < 69; i++)
    ASSERT_EQ(0, capn_setp(nodes[i], 2, nodes[i + 1]));
  ASSERT_EQ(0, capn_setp(nodes[69], 2, nodes[0]));

  {
    const int flags_list[] = {CAPN_DYN_COMPACT | CAPN_DYN_PLAIN, CAPN_DYN_PLAIN,
                             CAPN_DYN_COMPACT, 0};
    const size_t used_list[] = {3072, 4096, 3072, 6144};
    int fi;

    for (fi = 0; fi < 4; fi++) {
      c.decode_err = 0;
      c.traversal_used = 0;
      out = capn_dyn_to_json(&u, nodes[0], flags_list[fi]);
      EXPECT_EQ(nullptr, out) << flags_list[fi];
      EXPECT_EQ(1, c.decode_err) << flags_list[fi];
      EXPECT_EQ(used_list[fi], c.traversal_used) << flags_list[fi];
      free(out);
    }
  }
  capn_free(&c);

  capn_init_malloc(&c);
  for (i = 0; i < 70; i++) {
    nodes[i] = capn_new_struct(capn_root(&c).seg, 8, 3);
    capn_write16(nodes[i], 0, 1);
    ASSERT_EQ(0, capn_setp(nodes[i], 0, capn_new_struct(nodes[i].seg, 8, 0)));
  }
  for (i = 0; i < 69; i++)
    ASSERT_EQ(0, capn_setp(nodes[i], 2, nodes[i + 1]));
  {
    const int flags_list[] = {CAPN_DYN_COMPACT | CAPN_DYN_PLAIN, CAPN_DYN_PLAIN,
                             CAPN_DYN_COMPACT, 0};
    const size_t used_list[] = {3072, 4096, 3072, 6144};
    int fi;

    for (fi = 0; fi < 4; fi++) {
      c.decode_err = 0;
      c.traversal_used = 0;
      out = capn_dyn_to_json(&u, nodes[0], flags_list[fi]);
      EXPECT_EQ(nullptr, out) << "open " << flags_list[fi];
      EXPECT_EQ(1, c.decode_err) << "open " << flags_list[fi];
      EXPECT_EQ(used_list[fi], c.traversal_used) << "open " << flags_list[fi];
      free(out);
    }
  }
  capn_free(&c);
}

/* A zero union whose default arm is a null pointer to a union is {}.
 * A later arm that points at that zero struct is {"b":{}}. */
TEST(JsonAnn, ZeroUnionOmitsNullDefaultArm) {
  struct capn_dyn_field f[3];
  struct capn_dyn_struct u, empty;
  struct capn c;
  capn_ptr zero, child, inner;
  char *out;

  zstruct(&empty, "Empty", 0, NULL, 0);
  empty.data_words = 1;
  zfield(&f[0], "decoy", CAPN_DYN_STRUCT);
  f[0].type.st = &empty;
  zfield(&f[1], "a", CAPN_DYN_STRUCT);
  f[1].discriminant = 0;
  f[1].offset = 1;
  f[1].type.st = &u;
  zfield(&f[2], "b", CAPN_DYN_STRUCT);
  f[2].discriminant = 1;
  f[2].offset = 2;
  f[2].type.st = &u;
  zstruct(&u, "U2", 3, f, 3);
  u.data_words = 1;
  u.union_count = 2;
  u.union_offset = 0;

  capn_init_malloc(&c);
  zero = capn_new_struct(capn_root(&c).seg, 8, 3);
  c.decode_err = 0;
  out = capn_dyn_to_json(&u, zero, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(2, (int)strlen(out));
  EXPECT_EQ(1415952421u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&u, zero, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{}", out);
  EXPECT_EQ(1415952421u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);

  child = capn_new_struct(capn_root(&c).seg, 8, 3);
  inner = capn_new_struct(capn_root(&c).seg, 8, 3);
  capn_write16(child, 0, 1);
  ASSERT_EQ(0, capn_setp(child, 2, inner));
  c.decode_err = 0;
  out = capn_dyn_to_json(&u, child, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"b\":{}}", out);
  EXPECT_EQ(8, (int)strlen(out));
  EXPECT_EQ(457202789u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&u, child, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"b\": {}}", out);
  EXPECT_EQ(9, (int)strlen(out));
  EXPECT_EQ(145166945u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A fork whose last node points at the root makes 1.4.0 throw.
 * Length 62, and a builder at length 64, stay on the live path and return no document.
 * A wire read at 64, and both reads at 70 and 130, keep the base prefix.
 * decode_err is 1. */
TEST(JsonAnn, ForkCycleReturnsNoDocument) {
  struct capn_dyn_field lf, ff[2];
  struct capn_dyn_struct leaf, fork;
  const int ns[] = {62, 64, 70, 130};
  int n;

  zfield(&lf, "n", CAPN_DYN_INT32);
  zstruct(&leaf, "Leaf", 0, &lf, 1);
  leaf.data_words = 1;
  zfield(&ff[0], "leaf", CAPN_DYN_STRUCT);
  ff[0].type.st = &leaf;
  zfield(&ff[1], "nxt", CAPN_DYN_STRUCT);
  ff[1].offset = 1;
  ff[1].type.st = &fork;
  zstruct(&fork, "Fork", 2, ff, 2);

  for (n = 0; n < 4; n++) {
    struct capn c;
    capn_ptr *nodes;
    char *out;
    int i;

    nodes = (capn_ptr *)calloc((size_t)ns[n], sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    capn_init_malloc(&c);
    for (i = 0; i < ns[n]; i++) {
      capn_ptr one = capn_new_struct(capn_root(&c).seg, 8, 0);

      nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 2);
      capn_write32(one, 0, (uint32_t)i);
      ASSERT_EQ(0, capn_setp(nodes[i], 0, one));
    }
    for (i = 0; i < ns[n] - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
    ASSERT_EQ(0, capn_setp(nodes[ns[n] - 1], 1, nodes[0]));

    {
      const int flags_list[] = {CAPN_DYN_COMPACT, 0, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN,
                               CAPN_DYN_PLAIN};
      int fi;
      int deep = ns[n] > 64;

      for (fi = 0; fi < 4; fi++) {
        int pretty = (flags_list[fi] & CAPN_DYN_COMPACT) == 0;

        c.decode_err = 0;
        out = capn_dyn_to_json(&fork, nodes[0], flags_list[fi]);
        if (deep) {
          ASSERT_NE(nullptr, out) << ns[n] << " " << flags_list[fi];
          EXPECT_EQ(pretty ? 9718 : 1528, (int)strlen(out)) << ns[n];
          EXPECT_EQ(pretty ? 3062070337u : 1692936961u, fnv1a(out)) << ns[n];
        } else
          EXPECT_EQ(nullptr, out) << ns[n];
        EXPECT_EQ(1, c.decode_err) << ns[n];
        free(out);
      }
    }

    ASSERT_EQ(0, capn_set_root(&c, nodes[0]));
    for (i = 0; i < 4; i++) {
      capn_ptr wire;
      int pretty = (i & CAPN_DYN_COMPACT) == 0;
      int deep = ns[n] > 64 || ns[n] == 64;

      c.traversal_used = 0;
      c.decode_err = 0;
      wire = capn_getp(capn_root(&c), 0, 1);
      out = capn_dyn_to_json(&fork, wire, i);
      if (deep && ns[n] >= 64) {
        ASSERT_NE(nullptr, out) << "wire " << ns[n] << i;
        EXPECT_EQ(pretty ? 9440 : 1504, (int)strlen(out)) << ns[n];
        EXPECT_EQ(pretty ? 3709321796u : 3542452716u, fnv1a(out)) << ns[n];
      } else
        EXPECT_EQ(nullptr, out) << "wire " << ns[n] << i;
      EXPECT_EQ(1, c.decode_err) << "wire " << ns[n] << i;
      free(out);
    }
    capn_free(&c);
    free(nodes);
  }
}

/* Ten nodes of struct D { a @0 :D; b @1 :D }, both pointers at the next.
 * The graph is a shared tree. Compact form is 6645 bytes, FNV 287722456.
 * One hundred list elements share one child whose k is 7.
 * Compact form is 1408 bytes, FNV 1361695268.
 * decode_err stays 0. */
TEST(JsonAnn, SharedSubtreeEncodesInFull) {
  struct capn_dyn_field dfs[2], cf, ef, ff;
  struct capn_dyn_struct diamond, child, elem, fan;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr nodes[10], root, list, one;
  char *out;
  int i, flags;

  zfield(&dfs[0], "a", CAPN_DYN_STRUCT);
  zfield(&dfs[1], "b", CAPN_DYN_STRUCT);
  dfs[1].offset = 1;
  zstruct(&diamond, "D", 2, dfs, 2);
  dfs[0].type.st = &diamond;
  dfs[1].type.st = &diamond;
  capn_init_malloc(&c);
  for (i = 0; i < 10; i++)
    nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 2);
  for (i = 0; i < 9; i++) {
    ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
    ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
  }
  for (flags = 0; flags < 4; flags++) {
    int pretty = (flags & CAPN_DYN_COMPACT) == 0;

    c.decode_err = 0;
    out = capn_dyn_to_json(&diamond, nodes[0], flags);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(pretty ? 11506 : 6645, (int)strlen(out)) << flags;
    EXPECT_EQ(pretty ? 2008097308u : 287722456u, fnv1a(out)) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);

  zfield(&cf, "k", CAPN_DYN_INT32);
  zstruct(&child, "Child", 0, &cf, 1);
  child.data_words = 1;
  zfield(&ef, "c", CAPN_DYN_STRUCT);
  ef.type.st = &child;
  zstruct(&elem, "E", 1, &ef, 1);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &elem;
  zfield(&ff, "xs", CAPN_DYN_LIST);
  ff.type.elem = &et;
  zstruct(&fan, "Fan", 1, &ff, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  one = capn_new_struct(root.seg, 8, 0);
  capn_write32(one, 0, 7);
  list = capn_new_struct_list(root.seg, 100, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, list));
  for (i = 0; i < 100; i++) {
    capn_ptr el = capn_getp(list, i, 0);
    ASSERT_EQ(0, capn_setp(el, 0, one));
  }
  for (flags = 0; flags < 4; flags++) {
    int pretty = (flags & CAPN_DYN_COMPACT) == 0;

    c.decode_err = 0;
    out = capn_dyn_to_json(&fan, root, flags);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(pretty ? 1708 : 1408, (int)strlen(out)) << flags;
    EXPECT_EQ(pretty ? 603077678u : 1361695268u, fnv1a(out)) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Wire diamond of 512 data words.
 * Compact form keeps the bytes written before the traversal stop.
 * Compact depth 13 is 53035 bytes, hash 523138499.
 * Compact depth 14 is 53041 bytes, hash 2839300616.
 * Spaced form returns no document.
 * decode_err is 1.
 * A list of 131071 elements sharing one 64-word struct keeps a compact
 * document of 1193631 bytes, hash 3530969924.
 * Width 131072 keeps 1193634 bytes, hash 4190369284.
 * The follow the budget stopped is omitted.
 * Spaced form returns no document.
 * decode_err is 1. */
TEST(JsonAnn, WireSharedPastTraversalLimitMatches140) {
  struct capn_dyn_field dfs[2], cf, ef, ff;
  struct capn_dyn_struct diamond, child, elem, fan_s;
  struct capn_dyn_type et;
  struct capn built, wire;
  capn_ptr *nodes, root, one, list, got;
  uint8_t *buf;
  int64_t sz;
  char *out;
  int i, flags, di;
  const int depths[] = {13, 14};
  const int words = 512;
  const int wides[] = {131071, 131072};

  zfield(&dfs[0], "a", CAPN_DYN_STRUCT);
  zfield(&dfs[1], "b", CAPN_DYN_STRUCT);
  dfs[1].offset = 1;
  zstruct(&diamond, "D", 2, dfs, 2);
  diamond.data_words = words;
  dfs[0].type.st = &diamond;
  dfs[1].type.st = &diamond;
  for (di = 0; di < 2; di++) {
    const int depth = depths[di];

    nodes = (capn_ptr *)calloc((size_t)depth, sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    capn_init_malloc(&built);
    for (i = 0; i < depth; i++)
      nodes[i] = capn_new_struct(capn_root(&built).seg, words * 8, 2);
    for (i = 0; i < depth - 1; i++) {
      ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
      ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
    }
    ASSERT_EQ(0, capn_set_root(&built, nodes[0]));
    sz = capn_size(&built);
    buf = (uint8_t *)malloc((size_t)sz);
    ASSERT_NE(nullptr, buf);
    ASSERT_EQ(sz, capn_write_mem(&built, buf, sz, 0));
    capn_free(&built);
    free(nodes);
    ASSERT_EQ(0, capn_init_mem(&wire, buf, (size_t)sz, 0));
    got = capn_getp(capn_root(&wire), 0, 1);
    ASSERT_EQ(CAPN_STRUCT, got.type);
    for (flags = 0; flags < 4; flags++) {
      int pretty = (flags & CAPN_DYN_COMPACT) == 0;

      wire.decode_err = 0;
      wire.traversal_used = 0;
      out = capn_dyn_to_json(&diamond, got, flags);
      EXPECT_EQ(1, wire.decode_err) << flags;
      if (pretty) {
        EXPECT_EQ(nullptr, out) << flags;
      } else if (depth == 13) {
        ASSERT_NE(nullptr, out) << flags;
        EXPECT_EQ(53035, (int)strlen(out)) << flags;
        EXPECT_EQ(523138499u, fnv1a(out)) << flags;
      } else {
        ASSERT_NE(nullptr, out) << flags;
        EXPECT_EQ(53041, (int)strlen(out)) << flags;
        EXPECT_EQ(2839300616u, fnv1a(out)) << flags;
      }
      {
        /* A doubled segment changes the far pointer offsets.
         * The walk that stops at the 64 MiB cap reports a different
         * count. */
        size_t want = depth == 13 ? (size_t)67104816u : (size_t)67108384u;

        if (pretty)
          want = depth == 13 ? (size_t)67104816u : (size_t)67108400u;
        EXPECT_EQ(want, wire.traversal_used) << flags;
      }
      free(out);
    }
    capn_free(&wire);
    free(buf);
  }

  zfield(&cf, "k", CAPN_DYN_UINT64);
  zstruct(&child, "Child", 0, &cf, 1);
  child.data_words = 64;
  zfield(&ef, "c", CAPN_DYN_STRUCT);
  ef.type.st = &child;
  zstruct(&elem, "E", 1, &ef, 1);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &elem;
  zfield(&ff, "xs", CAPN_DYN_LIST);
  ff.type.elem = &et;
  zstruct(&fan_s, "Fan", 1, &ff, 1);
  for (di = 0; di < 2; di++) {
    const int wide = wides[di];

    capn_init_malloc(&built);
    root = capn_new_struct(capn_root(&built).seg, 0, 1);
    one = capn_new_struct(root.seg, 64 * 8, 0);
    capn_write64(one, 0, 7);
    list = capn_new_struct_list(root.seg, wide, 0, 1);
    ASSERT_EQ(0, capn_setp(root, 0, list));
    for (i = 0; i < wide; i++) {
      capn_ptr el = capn_getp(list, i, 0);
      ASSERT_EQ(0, capn_setp(el, 0, one));
    }
    ASSERT_EQ(0, capn_set_root(&built, root));
    sz = capn_size(&built);
    buf = (uint8_t *)malloc((size_t)sz);
    ASSERT_NE(nullptr, buf);
    ASSERT_EQ(sz, capn_write_mem(&built, buf, sz, 0));
    capn_free(&built);
    ASSERT_EQ(0, capn_init_mem(&wire, buf, (size_t)sz, 0));
    got = capn_getp(capn_root(&wire), 0, 1);
    ASSERT_EQ(CAPN_STRUCT, got.type);
    for (flags = 0; flags < 4; flags++) {
      int spaced = (flags & CAPN_DYN_COMPACT) == 0;

      wire.decode_err = 0;
      wire.traversal_used = 0;
      out = capn_dyn_to_json(&fan_s, got, flags);
      EXPECT_EQ(1, wire.decode_err) << flags << " " << wide;
      if (spaced) {
        EXPECT_EQ(nullptr, out) << flags << " " << wide;
      } else {
        ASSERT_NE(nullptr, out) << flags << " " << wide;
        EXPECT_EQ(wide == 131072 ? 1193634 : 1193631, (int)strlen(out))
            << flags << " " << wide;
        EXPECT_EQ(wide == 131072 ? 4190369284u : 3530969924u, fnv1a(out))
            << flags << " " << wide;
      }
      /* Spaced form stops where the base encoder stops.
       * Compact form fills the session budget on both widths. */
      EXPECT_EQ(spaced ? (wide == 131072 ? (size_t)67108560u
                                         : (size_t)67108528u)
                       : (size_t)67108864u,
                wire.traversal_used)
          << flags << " " << wide;
      free(out);
    }
    capn_free(&wire);
    free(buf);
  }
}

/* Cap'n Proto 1.6.1 on the same bytes as WireSharedPastTraversalLimitMatches140.
 * 1.4.0 writes the same documents.
 * The tool writes depth 13 as 53237 bytes, hash 199712728.
 * Depth 14 is 106485 bytes, hash 746449624.
 * The tool's own budget is above the library default, so depth 14 still
 * writes a document there.
 * A fan stream from this builder has 9 segments. 1.6.1 reads that
 * stream. Width 131071 is 2097144 bytes, hash 2478837041. Width
 * 131072 is 2097160 bytes, hash 105722628. */
static std::string capnp_version_line() {
  if (!capnp_present())
    return "";
  std::vector<std::string> argv;
  argv.push_back(capnp_bin());
  argv.push_back("--version");
  CmdResult r = run_argv(argv, "", 0);
  return r.out + r.err;
}

static std::string strip_nl(std::string s) {
  if (!s.empty() && s[s.size() - 1] == '\n')
    s.resize(s.size() - 1);
  return s;
}

/* stderr goes to a file. A pipe fills up on the fan stream and the
 * tool blocks. */
static CmdResult run_to_files(const std::vector<std::string> &argv, const void *data,
                              size_t len) {
  CmdResult r;
  const char *tmp_dir = std::getenv("TMPDIR");
  char in_name[512];
  char err_name[512];
  char out_name[512];
  int in_nw;
  int err_nw;
  int out_nw;
  int in_fd;
  int err_fd;
  int out_fd;

  if (tmp_dir == nullptr || tmp_dir[0] == '\0')
    tmp_dir = ".";
  in_nw = std::snprintf(in_name, sizeof in_name, "%s/capn-oracle-in-XXXXXX", tmp_dir);
  err_nw = std::snprintf(err_name, sizeof err_name, "%s/capn-oracle-err-XXXXXX", tmp_dir);
  out_nw = std::snprintf(out_name, sizeof out_name, "%s/capn-oracle-out-XXXXXX", tmp_dir);
  in_fd = (in_nw > 0 && (size_t)in_nw < sizeof in_name) ? mkstemp(in_name) : -1;
  err_fd = (err_nw > 0 && (size_t)err_nw < sizeof err_name) ? mkstemp(err_name) : -1;
  out_fd = (out_nw > 0 && (size_t)out_nw < sizeof out_name) ? mkstemp(out_name) : -1;
  pid_t pid;
  int st = 0;

  r.status = -1;
  if (in_fd < 0 || err_fd < 0 || out_fd < 0) {
    r.err = "temp file failed";
    if (in_fd >= 0) {
      close(in_fd);
      unlink(in_name);
    }
    if (err_fd >= 0) {
      close(err_fd);
      unlink(err_name);
    }
    if (out_fd >= 0) {
      close(out_fd);
      unlink(out_name);
    }
    return r;
  }
  if (write(in_fd, data, len) != (ssize_t)len) {
    r.err = "temp write failed";
    close(in_fd);
    close(err_fd);
    close(out_fd);
    unlink(in_name);
    unlink(err_name);
    unlink(out_name);
    return r;
  }
  lseek(in_fd, 0, SEEK_SET);
  pid = fork();
  if (pid == 0) {
    if (dup2(in_fd, STDIN_FILENO) < 0 || dup2(err_fd, STDERR_FILENO) < 0 ||
        dup2(out_fd, STDOUT_FILENO) < 0)
      _exit(127);
    close(in_fd);
    close(err_fd);
    close(out_fd);
    std::vector<char *> cargv;
    for (size_t i = 0; i < argv.size(); i++)
      cargv.push_back(const_cast<char *>(argv[i].c_str()));
    cargv.push_back(NULL);
    execv(argv[0].c_str(), cargv.data());
    _exit(127);
  }
  close(in_fd);
  close(err_fd);
  close(out_fd);
  if (pid > 0 && waitpid(pid, &st, 0) > 0 && WIFEXITED(st))
    r.status = WEXITSTATUS(st);
  r.err = read_file_text(err_name);
  r.out = read_file_text(out_name);
  unlink(in_name);
  unlink(err_name);
  unlink(out_name);
  return r;
}

TEST(JsonAnn, BudgetOracle140) {
  if (capnp_version_line().find("1.6.1") == std::string::npos)
    GTEST_SKIP();
  struct capn_dyn_field dfs[2];
  struct capn_dyn_struct diamond;
  std::string schema = join_path(source_root(), "tests/json-budget.capnp");
  const int depths[] = {13, 14};
  const int want_len[] = {53237, 106485};
  const uint32_t want_hash[] = {199712728u, 746449624u};
  int di;

  zfield(&dfs[0], "a", CAPN_DYN_STRUCT);
  zfield(&dfs[1], "b", CAPN_DYN_STRUCT);
  dfs[1].offset = 1;
  zstruct(&diamond, "D", 2, dfs, 2);
  diamond.data_words = 512;
  dfs[0].type.st = &diamond;
  dfs[1].type.st = &diamond;
  for (di = 0; di < 2; di++) {
    struct capn built;
    capn_ptr *nodes;
    uint8_t *buf;
    int64_t sz;
    int i, depth = depths[di];
    std::vector<std::string> argv;
    CmdResult r;
    std::string doc;

    nodes = (capn_ptr *)calloc((size_t)depth, sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    capn_init_malloc(&built);
    for (i = 0; i < depth; i++)
      nodes[i] = capn_new_struct(capn_root(&built).seg, 512 * 8, 2);
    for (i = 0; i < depth - 1; i++) {
      ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
      ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
    }
    ASSERT_EQ(0, capn_set_root(&built, nodes[0]));
    sz = capn_size(&built);
    buf = (uint8_t *)malloc((size_t)sz);
    ASSERT_NE(nullptr, buf);
    ASSERT_EQ(sz, capn_write_mem(&built, buf, (size_t)sz, 0));
    capn_free(&built);
    free(nodes);
    argv.push_back(capnp_bin());
    argv.push_back("convert");
    argv.push_back("binary:json");
    argv.push_back("--short");
    argv.push_back(schema);
    argv.push_back("Diamond");
    r = run_argv(argv, buf, (size_t)sz);
    free(buf);
    EXPECT_EQ(0, r.status) << r.err;
    doc = strip_nl(r.out);
    EXPECT_EQ(want_len[di], (int)doc.size()) << di;
    EXPECT_EQ(want_hash[di], fnv1a(doc.c_str())) << di;
  }

  {
    const int wides[] = {131071, 131072};
    int wi;

    for (wi = 0; wi < 2; wi++) {
      struct capn built;
      capn_ptr root, one, list;
      uint8_t *buf;
      int64_t sz;
      int i, wide = wides[wi];
      std::vector<std::string> argv;
      CmdResult r;
      std::string doc;

      capn_init_malloc(&built);
      root = capn_new_struct(capn_root(&built).seg, 0, 1);
      one = capn_new_struct(root.seg, 64 * 8, 0);
      capn_write64(one, 0, 7);
      list = capn_new_struct_list(root.seg, wide, 0, 1);
      ASSERT_EQ(0, capn_setp(root, 0, list));
      for (i = 0; i < wide; i++) {
        capn_ptr el = capn_getp(list, i, 0);
        ASSERT_EQ(0, capn_setp(el, 0, one));
      }
      ASSERT_EQ(0, capn_set_root(&built, root));
      EXPECT_EQ(9u, built.segnum) << wide;
      sz = capn_size(&built);
      buf = (uint8_t *)malloc((size_t)sz);
      ASSERT_NE(nullptr, buf);
      ASSERT_EQ(sz, capn_write_mem(&built, buf, (size_t)sz, 0));
      capn_free(&built);
      argv.push_back(capnp_bin());
      argv.push_back("convert");
      argv.push_back("binary:json");
      argv.push_back("--short");
      argv.push_back(schema);
      argv.push_back("Fan");
      r = run_to_files(argv, buf, (size_t)sz);
      free(buf);
      EXPECT_EQ(0, r.status) << wide << " " << r.err;
      doc = strip_nl(r.out);
      EXPECT_EQ(wide == 131072 ? 2097160 : 2097144, (int)doc.size()) << wide;
      EXPECT_EQ(wide == 131072 ? 105722628u : 2478837041u, fnv1a(doc.c_str()))
          << wide;
    }
  }
}

/* Discriminant 0 selects a null struct arm, and z is 2.
 * Plain mode writes the integer and omits that arm.
 * Annotated mode writes the arm's default image. */
TEST(JsonAnn, PlainOmitsNullStructArm) {
  struct capn_dyn_field af, fs[2];
  struct capn_dyn_struct arm, nest;
  struct capn c;
  capn_ptr root;
  char *out;
  int flags;
  const char *expect[4] = {
      "{\"z\": 2, \"t\": {\"a\": 0}}",
      "{\"z\":2,\"t\":{\"a\":0}}",
      "{\"z\": 2}",
      "{\"z\":2}"};
  const uint32_t hashes[4] = {71731188u, 2768492056u, 1426235811u, 2897114023u};

  zfield(&af, "a", CAPN_DYN_INT32);
  zstruct(&arm, "A", 0, &af, 1);
  arm.data_words = 1;
  zfield(&fs[0], "z", CAPN_DYN_INT32);
  zfield(&fs[1], "t", CAPN_DYN_STRUCT);
  fs[1].type.st = &arm;
  fs[1].discriminant = 0;
  zstruct(&nest, "PFNest", 1, fs, 2);
  nest.data_words = 1;
  nest.union_count = 1;
  nest.union_offset = 2;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 2));
  ASSERT_EQ(0, capn_write16(root, 4, 0));
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&nest, root, flags);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ(expect[flags], out) << flags;
    EXPECT_EQ(hashes[flags], fnv1a(out)) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* G0(T) through G64(T), with Root.x bound to Payload and k set to 7.
 * Compact form is 403 bytes, FNV 719084451.
 * decode_err stays 0. */
TEST(JsonAnn, GenericChainOfSixtyFiveWritesTheLeaf) {
  enum { N = 65 };
  static struct capn_dyn_struct gs[N], payload, root_s;
  static struct capn_dyn_field gf[N], pf, rf;
  static struct capn_dyn_type param[N], leaf;
  static struct capn_dyn_scope sc[N], root_sc;
  static struct capn_dyn_brand br[N], root_br;
  struct capn c;
  capn_ptr nodes[N + 1], pay, top;
  char *out;
  int i, flags;

  memset(gs, 0, sizeof gs);
  memset(gf, 0, sizeof gf);
  memset(param, 0, sizeof param);
  memset(sc, 0, sizeof sc);
  memset(br, 0, sizeof br);
  memset(&payload, 0, sizeof payload);
  memset(&pf, 0, sizeof pf);
  pf.name = "k";
  pf.type.kind = CAPN_DYN_INT32;
  pf.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  payload.name = "Payload";
  payload.id = 0x2000;
  payload.data_words = 1;
  payload.nfields = 1;
  payload.fields = &pf;
  memset(&leaf, 0, sizeof leaf);
  leaf.kind = CAPN_DYN_STRUCT;
  leaf.st = &payload;
  for (i = 0; i < N; i++) {
    gs[i].name = (i == 0) ? "G0" : "Gn";
    gs[i].id = 0x1000 + (uint64_t)i;
    gs[i].pointers = 1;
    gs[i].nfields = 1;
    gs[i].fields = &gf[i];
    gf[i].name = (i == 0) ? "v" : "n";
    gf[i].discriminant = CAPN_DYN_NO_DISCRIMINANT;
    if (i == 0) {
      gf[i].type.kind = CAPN_DYN_PARAM;
      gf[i].type.scope_id = gs[0].id;
      gf[i].type.index = 0;
    } else {
      gf[i].type.kind = CAPN_DYN_STRUCT;
      gf[i].type.st = &gs[i - 1];
      param[i].kind = CAPN_DYN_PARAM;
      param[i].scope_id = gs[i].id;
      param[i].index = 0;
      sc[i].scope_id = gs[i - 1].id;
      sc[i].nparams = 1;
      sc[i].params = &param[i];
      br[i].nscopes = 1;
      br[i].scopes = &sc[i];
      gf[i].type.brand = &br[i];
    }
  }
  memset(&rf, 0, sizeof rf);
  rf.name = "x";
  rf.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  rf.type.kind = CAPN_DYN_STRUCT;
  rf.type.st = &gs[N - 1];
  root_sc.scope_id = gs[N - 1].id;
  root_sc.nparams = 1;
  root_sc.params = &leaf;
  root_br.nscopes = 1;
  root_br.scopes = &root_sc;
  rf.type.brand = &root_br;
  memset(&root_s, 0, sizeof root_s);
  root_s.name = "Root";
  root_s.pointers = 1;
  root_s.nfields = 1;
  root_s.fields = &rf;

  capn_init_malloc(&c);
  pay = capn_new_struct(capn_root(&c).seg, 8, 0);
  capn_write32(pay, 0, 7);
  nodes[0] = pay;
  for (i = 0; i < N; i++) {
    nodes[i + 1] = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_EQ(0, capn_setp(nodes[i + 1], 0, nodes[i]));
  }
  top = capn_new_struct(capn_root(&c).seg, 0, 1);
  ASSERT_EQ(0, capn_setp(top, 0, nodes[N]));
  for (flags = 0; flags < 4; flags++) {
    int pretty = (flags & CAPN_DYN_COMPACT) == 0;

    c.decode_err = 0;
    out = capn_dyn_to_json(&root_s, top, flags);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(pretty ? 450 : 386, (int)strlen(out)) << flags;
    EXPECT_EQ(pretty ? 3816262159u : 1164136783u, fnv1a(out)) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* struct Node(T) { v @0 :T; next @1 :Node(T); } with T bound to Payload.
 * Depth 1 and depth 10 match the 1.4.0 default JsonCodec.
 * Depth 70 matches JsonCodec with nestingLimit 128.
 * The default reader throws expected nestingLimit > 0 on that wire.
 * Compact depth 1 is 19 bytes, FNV 2965086785.
 * Pretty depth 1 is 22 bytes, FNV 2147622197.
 * Compact depth 10 is 208 bytes, FNV 3150513990.
 * Pretty depth 10 is 373 bytes, FNV 2652862384.
 * Compact depth 70 is 1468 bytes, FNV 1428513114.
 * Pretty depth 70 is 10993 bytes, FNV 2017716472.
 * decode_err stays 0. */
TEST(JsonAnn, RecursiveGenericResolvesTheParameter) {
  const int depths[3] = {1, 10, 70};
  const int compact_len[3] = {19, 208, 1331};
  const int pretty_len[3] = {22, 373, 9270};
  const uint32_t compact_fnv[3] = {2965086785u, 3150513990u, 1055671532u};
  const uint32_t pretty_fnv[3] = {2147622197u, 2652862384u, 2512436104u};
  int row;

  for (row = 0; row < 3; row++) {
    struct capn_dyn_struct node, payload, root_s;
    struct capn_dyn_field nf[2], pf, rf;
    struct capn_dyn_type param_t, payload_t;
    struct capn_dyn_scope self_sc, root_sc;
    struct capn_dyn_brand self_br, root_br;
    struct capn c;
    capn_ptr pay, prev, cur, box;
    char *out;
    int depth = depths[row];
    int i, flags;

    zfield(&pf, "k", CAPN_DYN_INT32);
    zstruct(&payload, "Payload", 0, &pf, 1);
    payload.id = 0x11;
    payload.data_words = 1;
    memset(&payload_t, 0, sizeof payload_t);
    payload_t.kind = CAPN_DYN_STRUCT;
    payload_t.st = &payload;
    memset(&param_t, 0, sizeof param_t);
    param_t.kind = CAPN_DYN_PARAM;
    param_t.scope_id = 0x22;
    zfield(&nf[0], "v", CAPN_DYN_PARAM);
    nf[0].type.scope_id = 0x22;
    zfield(&nf[1], "next", CAPN_DYN_STRUCT);
    nf[1].offset = 1;
    zstruct(&node, "Node", 2, nf, 2);
    node.id = 0x22;
    nf[1].type.st = &node;
    memset(&self_sc, 0, sizeof self_sc);
    self_sc.scope_id = 0x22;
    self_sc.nparams = 1;
    self_sc.params = &param_t;
    memset(&self_br, 0, sizeof self_br);
    self_br.nscopes = 1;
    self_br.scopes = &self_sc;
    nf[1].type.brand = &self_br;
    zfield(&rf, "n", CAPN_DYN_STRUCT);
    rf.type.st = &node;
    memset(&root_sc, 0, sizeof root_sc);
    root_sc.scope_id = 0x22;
    root_sc.nparams = 1;
    root_sc.params = &payload_t;
    memset(&root_br, 0, sizeof root_br);
    root_br.nscopes = 1;
    root_br.scopes = &root_sc;
    rf.type.brand = &root_br;
    zstruct(&root_s, "Root", 1, &rf, 1);

    capn_init_malloc(&c);
    pay = capn_new_struct(capn_root(&c).seg, 8, 0);
    capn_write32(pay, 0, 7);
    prev = capn_new_struct(capn_root(&c).seg, 0, 2);
    ASSERT_EQ(0, capn_setp(prev, 0, pay));
    for (i = 1; i < depth; i++) {
      cur = capn_new_struct(capn_root(&c).seg, 0, 2);
      ASSERT_EQ(0, capn_setp(cur, 0, pay));
      ASSERT_EQ(0, capn_setp(cur, 1, prev));
      prev = cur;
    }
    box = capn_new_struct(capn_root(&c).seg, 0, 1);
    ASSERT_EQ(0, capn_setp(box, 0, prev));
    for (flags = 0; flags < 4; flags++) {
      int pretty = (flags & CAPN_DYN_COMPACT) == 0;

      c.decode_err = 0;
      out = capn_dyn_to_json(&root_s, box, flags);
      ASSERT_NE(nullptr, out) << depth << " " << flags;
      EXPECT_EQ(pretty ? pretty_len[row] : compact_len[row], (int)strlen(out))
          << depth << " " << flags;
      EXPECT_EQ(pretty ? pretty_fnv[row] : compact_fnv[row], fnv1a(out))
          << depth << " " << flags;
      EXPECT_EQ(depth >= 70 ? 1 : 0, c.decode_err) << depth << " " << flags;
      free(out);
    }
    capn_free(&c);
  }
}

/* Plain mode writes the schema enumerant. Annotated mode writes $Json.name.
 * A repeated JSON name returns no annotated document and the schema name
 * in plain mode, for a field and for a list. */
TEST(JsonAnn, PlainEnumUsesTheSchemaName) {
  struct capn_dyn_enum en;
  struct capn_dyn_field hue, xs;
  struct capn_dyn_struct hold, box;
  struct capn_dyn_type et;
  const char *names[2] = {"a", "b"};
  const char *jsons[2] = {"k", "k"};
  struct capn c;
  capn_ptr root;
  capn_list16 list;
  char *out;
  const struct capn_dyn_struct *bad = branded_box(1);

  zfield(&hue, "hue", CAPN_DYN_ENUM);
  hue.type.en = &Hue_dyn;
  zstruct(&hold, "HueHold", 0, &hue, 1);
  hold.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 2, 0);
  capn_dyn_set_bits(root, &hue, 1);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\":\"verde\"}", out);
  EXPECT_EQ(1584232335u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\":\"green\"}", out);
  EXPECT_EQ(2992043618u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\": \"green\"}", out);
  EXPECT_EQ(4183478510u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  memset(&en, 0, sizeof en);
  en.name = "Dup";
  en.n = 2;
  en.names = names;
  en.json_names = jsons;
  zfield(&hue, "hue", CAPN_DYN_ENUM);
  hue.type.en = &en;
  zstruct(&hold, "DupHold", 0, &hue, 1);
  hold.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 2, 0);
  capn_dyn_set_bits(root, &hue, 0);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\":\"a\"}", out);
  EXPECT_EQ(1334349906u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\": \"a\"}", out);
  EXPECT_EQ(3299365118u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);

  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_ENUM;
  et.en = &en;
  zfield(&xs, "xs", CAPN_DYN_LIST);
  xs.type.elem = &et;
  zstruct(&box, "DupList", 1, &xs, 1);
  capn_free(&c);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  list = capn_new_list16(root.seg, 1);
  capn_set16(list, 0, 0);
  ASSERT_EQ(0, capn_setp(root, 0, list.p));
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"xs\":[\"a\"]}", out);
  EXPECT_EQ(3363648713u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"xs\": [\"a\"]}", out);
  EXPECT_EQ(603183735u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  out = encode_box(bad, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN, fill_branded);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"box\":{\"value\":\"a\"}}", out);
  EXPECT_EQ(489689552u, fnv1a(out));
  free(out);
  out = encode_box(bad, CAPN_DYN_PLAIN, fill_branded);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"box\": {\"value\": \"a\"}}", out);
  EXPECT_EQ(144657232u, fnv1a(out));
  free(out);
}

/* A generic parameter whose enum count is non-negative.
 * Annotated mode returns no document when the JSON names repeat.
 * Plain mode writes the schema enumerant. */
TEST(JsonAnn, PositiveCountGenericRejectsRepeatedJsonNames) {
  static const char *names[2] = {"a", "b"};
  static const char *jsons[2] = {"k", "k"};
  static struct capn_dyn_enum en;
  static struct capn_dyn_type ty;
  static struct capn_dyn_scope sc;
  static struct capn_dyn_brand br;
  static struct capn_dyn_field field;
  static struct capn_dyn_struct box;
  struct capn c;
  capn_ptr root, inner;
  char *out;

  memset(&en, 0, sizeof en);
  en.name = "Dup";
  en.n = 2;
  en.names = names;
  en.json_names = jsons;
  memset(&ty, 0, sizeof ty);
  ty.kind = CAPN_DYN_ENUM;
  ty.en = &en;
  memset(&sc, 0, sizeof sc);
  sc.scope_id = ParamBox_dyn.id;
  sc.nparams = 1;
  sc.params = &ty;
  memset(&br, 0, sizeof br);
  br.nscopes = 1;
  br.scopes = &sc;
  memset(&field, 0, sizeof field);
  field.name = "box";
  field.discriminant = CAPN_DYN_NO_DISCRIMINANT;
  field.type.kind = CAPN_DYN_STRUCT;
  field.type.st = &ParamBox_dyn;
  field.type.brand = &br;
  memset(&box, 0, sizeof box);
  box.name = "BoxedDupN";
  box.pointers = 1;
  box.nfields = 1;
  box.fields = &field;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  inner = capn_new_struct(root.seg, ParamBox_dyn.data_words * 8, ParamBox_dyn.pointers);
  ASSERT_EQ(0, capn_setp(root, 0, inner));
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"box\":{\"value\":\"a\"}}", out);
  EXPECT_EQ(21, (int)strlen(out));
  EXPECT_EQ(489689552u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"box\": {\"value\": \"a\"}}", out);
  EXPECT_EQ(23, (int)strlen(out));
  EXPECT_EQ(144657232u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A builder Link chain is one list element wide.
 * 70, 2000, and 10000 structs keep the 543-byte compact prefix.
 * A wire read of the 70-struct chain is 535 compact bytes, hash 128627850.
 * decode_err is 1 on that wire read.
 * Spaced form is 1559 bytes, hash 577548140.
 * Develop reads 542 compact bytes, hash 1822264427, decode_err 0.
 * Develop spaced form is 1629 bytes, hash 2089760533. */
TEST(JsonAnn, LinkScalarChainMatches140) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  const int ns[3] = {70, 2000, 10000};
  const int compact_len[3] = {543, 543, 543};
  const uint32_t compact_fnv[3] = {1564294405u, 1564294405u, 1564294405u};
  const int pretty_len[3] = {1630, 1630, 1630};
  const uint32_t pretty_fnv[3] = {3076276363u, 3076276363u, 3076276363u};
  int n;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;

  for (n = 0; n < 3; n++) {
    struct capn c;
    capn_ptr root, cur, wire;
    char *out;
    int i;
    int flags;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    capn_write32(root, 0, 1);
    cur = root;
    for (i = 2; i <= ns[n]; i++) {
      capn_ptr lst = capn_new_struct_list(cur.seg, 1, 8, 1);
      capn_ptr el;

      ASSERT_EQ(0, capn_setp(cur, 0, lst));
      el = capn_getp(lst, 0, 0);
      ASSERT_NE(CAPN_NULL, el.type);
      capn_write32(el, 0, (uint32_t) i);
      cur = el;
    }
    for (flags = 0; flags < 4; flags++) {
      int pretty = (flags & CAPN_DYN_COMPACT) == 0;

      c.decode_err = 0;
      out = capn_dyn_to_json(&link, root, flags);
      ASSERT_NE(nullptr, out) << ns[n] << " " << flags;
      EXPECT_EQ(pretty ? pretty_len[n] : compact_len[n], (int) strlen(out))
          << ns[n] << " " << flags;
      EXPECT_EQ(pretty ? pretty_fnv[n] : compact_fnv[n], fnv1a(out))
          << ns[n] << " " << flags;
      EXPECT_EQ(1, c.decode_err) << ns[n] << " " << flags;
      free(out);
    }
    if (ns[n] == 70) {
      /* The wire reader stops on the list element at nesting 0.
       * That element is omitted. decode_err is 1. The closed prefix
       * matches a 32-node chain with an empty tail list. */
      ASSERT_EQ(0, capn_set_root(&c, root));
      c.traversal_used = 0;
      c.decode_err = 0;
      wire = capn_getp(capn_root(&c), 0, 1);
      out = capn_dyn_to_json(&link, wire, CAPN_DYN_COMPACT);
      ASSERT_NE(nullptr, out);
      EXPECT_EQ(535, (int)strlen(out));
      EXPECT_EQ(128627850u, fnv1a(out));
      EXPECT_EQ(1, c.decode_err);
      EXPECT_EQ(nullptr, strstr(out, "\"k\":0"));
      free(out);
      c.traversal_used = 0;
      c.decode_err = 0;
      wire = capn_getp(capn_root(&c), 0, 1);
      out = capn_dyn_to_json(&link, wire, 0);
      ASSERT_NE(nullptr, out);
      EXPECT_EQ(1559, (int)strlen(out));
      EXPECT_EQ(577548140u, fnv1a(out));
      EXPECT_EQ(1, c.decode_err);
      EXPECT_EQ(nullptr, strstr(out, "\"k\": 0"));
      free(out);
      c.traversal_used = 0;
      c.decode_err = 0;
      wire = capn_getp(capn_root(&c), 0, 1);
      out = capn_dyn_to_json(&link, wire, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
      ASSERT_NE(nullptr, out);
      EXPECT_EQ(535, (int)strlen(out));
      EXPECT_EQ(128627850u, fnv1a(out));
      EXPECT_EQ(1, c.decode_err);
      free(out);
      c.traversal_used = 0;
      c.decode_err = 0;
      wire = capn_getp(capn_root(&c), 0, 1);
      out = capn_dyn_to_json(&link, wire, CAPN_DYN_PLAIN);
      ASSERT_NE(nullptr, out);
      EXPECT_EQ(1559, (int)strlen(out));
      EXPECT_EQ(577548140u, fnv1a(out));
      EXPECT_EQ(1, c.decode_err);
      free(out);
    }
    capn_free(&c);
  }
}

/* Depth 32 stays in the document on the builder and on the wire.
 * Depth 33 on the builder ends at k 33 with decode_err 0.
 * The same bytes read back omit the unread element and set decode_err.
 * Cap'n Proto 1.4.0 throws "Message is too deeply-nested" at depth 33. */
TEST(JsonAnn, LinkScalarChainDepth33OmitsTheZeroElement) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr root, cur, wire;
  char *out;
  int i;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 1);
  cur = root;
  for (i = 2; i <= 33; i++) {
    capn_ptr lst = capn_new_struct_list(cur.seg, 1, 8, 1);
    capn_ptr el;

    ASSERT_EQ(0, capn_setp(cur, 0, lst));
    el = capn_getp(lst, 0, 0);
    ASSERT_NE(CAPN_NULL, el.type);
    capn_write32(el, 0, (uint32_t)i);
    cur = el;
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&link, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(543, (int)strlen(out));
  EXPECT_EQ(1564294405u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  EXPECT_NE(nullptr, strstr(out, "\"k\":33"));
  free(out);
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&link, wire, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(535, (int)strlen(out));
  EXPECT_EQ(128627850u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(nullptr, strstr(out, "\"k\":0"));
  EXPECT_NE(nullptr, strstr(out, "\"k\":32"));
  free(out);
  c.traversal_used = 0;
  c.decode_err = 0;
  wire = capn_getp(capn_root(&c), 0, 1);
  out = capn_dyn_to_json(&link, wire, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(1559, (int)strlen(out));
  EXPECT_EQ(577548140u, fnv1a(out));
  EXPECT_EQ(1, c.decode_err);
  EXPECT_EQ(nullptr, strstr(out, "\"k\": 0"));
  free(out);
  capn_free(&c);
}

/* SibRoot flattens Safe (n = 1) and SibCyc (n = 2, self flatten, pointer null).
 * Cap'n Proto 1.4.0 throws "cyclic JSON flattening detected".
 * Both modes return no document and decode_err is 1.
 * The same shape with the cyclic scalar named m keeps {"n":1,"m":2}. */
TEST(JsonAnn, NullFlattenCycleDropsTheDocument) {
  struct capn_dyn_field safe_f, cyc_f[2], root_f[2];
  struct capn_dyn_struct Safe, SibCyc, SibRoot;
  struct capn c;
  capn_ptr root, leaf, cyc;
  char *out;
  int flags;

  zfield(&safe_f, "n", CAPN_DYN_INT32);
  zstruct(&Safe, "Safe", 0, &safe_f, 1);
  Safe.data_words = 1;
  zfield(&cyc_f[0], "n", CAPN_DYN_INT32);
  zfield(&cyc_f[1], "self", CAPN_DYN_STRUCT);
  cyc_f[1].json_flatten = 1;
  zstruct(&SibCyc, "SibCyc", 1, cyc_f, 2);
  SibCyc.data_words = 1;
  cyc_f[1].type.st = &SibCyc;
  zfield(&root_f[0], "s", CAPN_DYN_STRUCT);
  root_f[0].json_flatten = 1;
  root_f[0].type.st = &Safe;
  zfield(&root_f[1], "c", CAPN_DYN_STRUCT);
  root_f[1].json_flatten = 1;
  root_f[1].offset = 1;
  root_f[1].type.st = &SibCyc;
  zstruct(&SibRoot, "SibRoot", 2, root_f, 2);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  leaf = capn_new_struct(root.seg, 8, 0);
  cyc = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_write32(leaf, 0, 1));
  ASSERT_EQ(0, capn_write32(cyc, 0, 2));
  ASSERT_EQ(0, capn_setp(root, 0, leaf));
  ASSERT_EQ(0, capn_setp(root, 1, cyc));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&SibRoot, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  cyc_f[0].name = "m";
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&SibRoot, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ(flags == 0 ? "{\"n\":1,\"m\":2}" : "{\"n\": 1, \"m\": 2}", out);
    EXPECT_EQ(0, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Union arms a and b share the JSON name k. Arm b is selected, value 9.
 * Cap'n Proto 1.4.0 throws "inserted row already exists in table".
 * Annotated compact and spaced return no document and decode_err is 1.
 * Plain uses the schema names, so the compact document keeps "b".
 * from_json of {"u":{"k":9}} fails. */
TEST(JsonAnn, UnionArmsSharingAJsonNameAreRejected) {
  struct capn_dyn_field arms[2], rf;
  struct capn_dyn_struct U, Root;
  struct capn c;
  capn_ptr root, st;
  struct capn_dyn_error err;
  char *out;
  int flags;
  const char *text = "{\"u\":{\"k\":9}}";

  zfield(&arms[0], "a", CAPN_DYN_INT32);
  arms[0].json_name = "k";
  arms[0].discriminant = 0;
  arms[0].offset = 1;
  zfield(&arms[1], "b", CAPN_DYN_INT32);
  arms[1].json_name = "k";
  arms[1].discriminant = 1;
  arms[1].offset = 1;
  zstruct(&U, "U", 0, arms, 2);
  U.data_words = 1;
  U.union_count = 2;
  U.union_offset = 0;
  zfield(&rf, "u", CAPN_DYN_STRUCT);
  rf.is_group = 1;
  rf.type.st = &U;
  zstruct(&Root, "Root", 0, &rf, 1);
  Root.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_dyn_set_which(&U, root, &arms[1]));
  ASSERT_EQ(0, capn_dyn_set_bits(root, &arms[1], 9));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&Root, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&Root, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_NE(nullptr, strstr(out, "\"b\":9"));
  free(out);
  memset(&st, 0, sizeof st);
  EXPECT_NE(0, capn_dyn_from_json(&Root, text, strlen(text), capn_root(&c).seg, &st, &err));
  capn_free(&c);
}

/* Union arms a and b use the JSON name "". Arm b is selected, value 9.
 * Cap'n Proto 1.4.0 throws "inserted row already exists in table".
 * Annotated compact and spaced return no document and decode_err is 1.
 * Plain uses the schema names, so the compact document keeps "b".
 * from_json of {"":9} fails. */
TEST(JsonAnn, UnionArmsWithAnEmptyJsonNameAreRejected) {
  struct capn_dyn_field arms[2];
  struct capn_dyn_struct U;
  struct capn c;
  capn_ptr root, st;
  struct capn_dyn_error err;
  char *out;
  int flags;
  const char *text = "{\"\":9}";

  zfield(&arms[0], "a", CAPN_DYN_INT32);
  arms[0].json_name = "";
  arms[0].discriminant = 0;
  arms[0].offset = 1;
  zfield(&arms[1], "b", CAPN_DYN_INT32);
  arms[1].json_name = "";
  arms[1].discriminant = 1;
  arms[1].offset = 1;
  zstruct(&U, "U", 0, arms, 2);
  U.data_words = 1;
  U.union_count = 2;
  U.union_offset = 0;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_dyn_set_which(&U, root, &arms[1]));
  ASSERT_EQ(0, capn_dyn_set_bits(root, &arms[1], 9));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&U, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&U, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_NE(nullptr, strstr(out, "\"b\":9"));
  free(out);
  memset(&st, 0, sizeof st);
  EXPECT_NE(0, capn_dyn_from_json(&U, text, strlen(text), capn_root(&c).seg, &st, &err));
  capn_free(&c);
}

/* P flattens A and A flattens P. A's pointer is null.
 * Both modes return no document and decode_err is 1.
 * Shared scalar name k and distinct name m follow the same rule.
 * Cap'n Proto 1.4.0 throws "cyclic JSON flattening detected"
 * while it loads this schema. */
TEST(JsonAnn, TwoTypeFlattenCycleDropsTheDocument) {
  struct capn_dyn_field pf[2], af[2];
  struct capn_dyn_struct P, A;
  struct capn c;
  capn_ptr root, other;
  char *out;
  int flags;

  zfield(&pf[0], "k", CAPN_DYN_INT32);
  zfield(&pf[1], "a", CAPN_DYN_STRUCT);
  pf[1].json_flatten = 1;
  pf[1].offset = 0;
  zfield(&af[0], "k", CAPN_DYN_INT32);
  zfield(&af[1], "p", CAPN_DYN_STRUCT);
  af[1].json_flatten = 1;
  af[1].offset = 0;
  zstruct(&P, "P", 1, pf, 2);
  P.data_words = 1;
  zstruct(&A, "A", 1, af, 2);
  A.data_words = 1;
  pf[1].type.st = &A;
  af[1].type.st = &P;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  other = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, other.type);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(other, 0, 2));
  ASSERT_EQ(0, capn_setp(root, 0, other));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&P, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  af[0].name = "m";
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&P, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Q flattens A, A flattens B, and B flattens Q. B's pointer is null.
 * The back edge is three types long. Both modes return no document
 * and decode_err is 1. Distinct names k, a, and b follow the same
 * rule as three scalars named k. */
TEST(JsonAnn, ThreeTypeFlattenCycleDropsTheDocument) {
  struct capn_dyn_field qf[2], af[2], bf[2];
  struct capn_dyn_struct Q, A, B;
  struct capn c;
  capn_ptr root, mid, leaf;
  char *out;
  int flags;

  zfield(&qf[0], "k", CAPN_DYN_INT32);
  zfield(&qf[1], "a", CAPN_DYN_STRUCT);
  qf[1].json_flatten = 1;
  zfield(&af[0], "k", CAPN_DYN_INT32);
  zfield(&af[1], "b", CAPN_DYN_STRUCT);
  af[1].json_flatten = 1;
  af[1].offset = 0;
  zfield(&bf[0], "k", CAPN_DYN_INT32);
  zfield(&bf[1], "q", CAPN_DYN_STRUCT);
  bf[1].json_flatten = 1;
  zstruct(&Q, "Q", 1, qf, 2);
  Q.data_words = 1;
  zstruct(&A, "A", 1, af, 2);
  A.data_words = 1;
  zstruct(&B, "B", 1, bf, 2);
  B.data_words = 1;
  qf[1].type.st = &A;
  af[1].type.st = &B;
  bf[1].type.st = &Q;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  mid = capn_new_struct(root.seg, 8, 1);
  leaf = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(mid, 0, 2));
  ASSERT_EQ(0, capn_write32(leaf, 0, 3));
  ASSERT_EQ(0, capn_setp(root, 0, mid));
  ASSERT_EQ(0, capn_setp(mid, 0, leaf));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&Q, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  af[0].name = "a";
  bf[0].name = "b";
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&Q, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* P flattens A and A flattens P. The scalars start distinct.
 * Both modes return no document and decode_err is 1.
 * A null back pointer does not keep the document. */
TEST(JsonAnn, DistinctKeyTwoTypeCycleDropsTheDocument) {
  struct capn_dyn_field pf[2], af[2];
  struct capn_dyn_struct P, A;
  struct capn c;
  capn_ptr root, other;
  char *out;
  int flags;

  zfield(&pf[0], "k", CAPN_DYN_INT32);
  zfield(&pf[1], "a", CAPN_DYN_STRUCT);
  pf[1].json_flatten = 1;
  zfield(&af[0], "m", CAPN_DYN_INT32);
  zfield(&af[1], "p", CAPN_DYN_STRUCT);
  af[1].json_flatten = 1;
  zstruct(&P, "P", 1, pf, 2);
  P.data_words = 1;
  zstruct(&A, "A", 1, af, 2);
  A.data_words = 1;
  pf[1].type.st = &A;
  af[1].type.st = &P;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  other = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(other, 0, 2));
  ASSERT_EQ(0, capn_setp(root, 0, other));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&P, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Root R flattens P. P and A flatten each other.
 * Shared key k and distinct keys r, p, and a both drop the document.
 * R's edge into P does not grant the inner keys a duplicate allowance.
 * decode_err is 1 in both modes. */
TEST(JsonAnn, OuterParentFlattenCycleDropsTheDocument) {
  struct capn_dyn_field rf[2], pf[2], af[2];
  struct capn_dyn_struct R, P, A;
  struct capn c;
  capn_ptr root, p, a;
  char *out;
  int flags;

  zfield(&rf[0], "k", CAPN_DYN_INT32);
  zfield(&rf[1], "p", CAPN_DYN_STRUCT);
  rf[1].json_flatten = 1;
  rf[1].offset = 0;
  zfield(&pf[0], "k", CAPN_DYN_INT32);
  zfield(&pf[1], "a", CAPN_DYN_STRUCT);
  pf[1].json_flatten = 1;
  pf[1].offset = 0;
  zfield(&af[0], "k", CAPN_DYN_INT32);
  zfield(&af[1], "p", CAPN_DYN_STRUCT);
  af[1].json_flatten = 1;
  af[1].offset = 0;
  zstruct(&R, "R", 1, rf, 2);
  R.data_words = 1;
  zstruct(&P, "P", 1, pf, 2);
  P.data_words = 1;
  zstruct(&A, "A", 1, af, 2);
  A.data_words = 1;
  rf[1].type.st = &P;
  pf[1].type.st = &A;
  af[1].type.st = &P;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  p = capn_new_struct(root.seg, 8, 1);
  a = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write32(p, 0, 2));
  ASSERT_EQ(0, capn_write32(a, 0, 3));
  ASSERT_EQ(0, capn_setp(root, 0, p));
  ASSERT_EQ(0, capn_setp(p, 0, a));
  ASSERT_EQ(0, capn_setp(a, 0, p));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&R, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  rf[0].name = "r";
  pf[0].name = "p";
  af[0].name = "a";
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&R, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* A set arm on a self-pointer makes 1.4.0 throw.
 * Every mode returns no document and decode_err is 1. */
TEST(JsonAnn, SetArmPrettySetsDecodeErr) {
  struct capn_dyn_field af, hf[6];
  struct capn_dyn_struct arm, hold;
  struct capn c;
  capn_ptr root, as;
  char *out;

  zfield(&af, "x", CAPN_DYN_INT32);
  zstruct(&arm, "Arm", 0, &af, 1);
  arm.data_words = 1;
  zfield(&hf[0], "k", CAPN_DYN_INT32);
  zfield(&hf[1], "s", CAPN_DYN_STRUCT);
  hf[1].type.st = &arm;
  hf[1].discriminant = 0;
  zfield(&hf[2], "t", CAPN_DYN_STRUCT);
  hf[2].type.st = &arm;
  hf[2].discriminant = 1;
  zfield(&hf[3], "u", CAPN_DYN_STRUCT);
  hf[3].type.st = &arm;
  hf[3].discriminant = 2;
  zfield(&hf[4], "v", CAPN_DYN_STRUCT);
  hf[4].type.st = &arm;
  hf[4].discriminant = 3;
  zfield(&hf[5], "nxt", CAPN_DYN_STRUCT);
  hf[5].offset = 1;
  hf[5].type.st = &hold;
  zstruct(&hold, "HoldU", 2, hf, 6);
  hold.data_words = 1;
  hold.union_count = 4;
  hold.union_offset = 2;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 2);
  capn_write32(root, 0, 9);
  capn_write16(root, 4, 0);
  as = capn_new_struct(root.seg, 8, 0);
  capn_write32(as, 0, 3);
  ASSERT_EQ(0, capn_setp(root, 0, as));
  ASSERT_EQ(0, capn_setp(root, 1, root));

  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A set AnyPointer drops the document, as Cap'n Proto C++ 1.6.1 JsonCodec
 * refuses to encode it. decode_err is 1.
 * An active AnyPointer arm whose word is zero drops the document under the
 * annotation handler too.
 * A set union arm charges the value read.
 * An unset union arm keeps the base encoder's empty value. */
TEST(JsonAnn, AcyclicAnyPointerAndUnionArmsMatchDevelop) {
  struct capn_dyn_field fs[4], innf;
  struct capn_dyn_struct hold, uni, inner_s;
  struct capn_dyn_type u32;
  struct capn c;
  capn_ptr root, obj, inner;
  capn_text tx;
  capn_data blob;
  capn_list8 bytes;
  capn_list32 nums;

  zfield(&fs[0], "any", CAPN_DYN_ANYPOINTER);
  zfield(&fs[1], "t", CAPN_DYN_TEXT);
  fs[1].offset = 1;
  zstruct(&hold, "Hold", 2, fs, 2);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  obj = capn_new_struct(root.seg, 8, 0);
  capn_write32(obj, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, obj));
  tx.str = "hi";
  tx.len = 2;
  tx.seg = NULL;
  ASSERT_EQ(0, capn_set_text(root, 1, tx));
  c.decode_err = 0;
  EXPECT_EQ(nullptr, capn_dyn_to_json(&hold, root, 0));
  EXPECT_EQ(1, c.decode_err);
  c.decode_err = 0;
  EXPECT_EQ(nullptr, capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT));
  EXPECT_EQ(1, c.decode_err);
  capn_free(&c);

  zfield(&fs[0], "any", CAPN_DYN_ANYPOINTER);
  fs[0].discriminant = 0;
  zstruct(&hold, "OnlyAny", 1, fs, 1);
  hold.union_count = 1;
  hold.union_offset = 0;
  hold.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  c.decode_err = 0;
  EXPECT_EQ(nullptr, capn_dyn_to_json(&hold, root, 0));
  EXPECT_EQ(1, c.decode_err);
  c.decode_err = 0;
  EXPECT_EQ(nullptr, capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT));
  EXPECT_EQ(1, c.decode_err);
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  zfield(&innf, "k", CAPN_DYN_INT32);
  zstruct(&inner_s, "Inn", 0, &innf, 1);
  inner_s.data_words = 1;
  memset(&u32, 0, sizeof u32);
  u32.kind = CAPN_DYN_UINT32;
  zfield(&fs[0], "t", CAPN_DYN_TEXT);
  fs[0].discriminant = 0;
  zfield(&fs[1], "d", CAPN_DYN_DATA);
  fs[1].discriminant = 1;
  zfield(&fs[2], "l", CAPN_DYN_LIST);
  fs[2].discriminant = 2;
  fs[2].type.elem = &u32;
  zfield(&fs[3], "s", CAPN_DYN_STRUCT);
  fs[3].discriminant = 3;
  fs[3].type.st = &inner_s;
  zstruct(&uni, "U", 1, fs, 4);
  uni.union_count = 4;
  uni.union_offset = 0;
  uni.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  ASSERT_EQ(0, capn_set_text(root, 0, tx));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\": \"hi\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(32u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\":\"hi\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\": \"\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\":\"\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 1));
  bytes = capn_new_list8(root.seg, 2);
  capn_set8(bytes, 0, 0x61);
  capn_set8(bytes, 1, 0x62);
  blob.p = bytes.p;
  ASSERT_EQ(0, capn_set_data(root, 0, blob));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\": [97, 98]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\":[97,98]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(8u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 1));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\": []}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\":[]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 2));
  nums = capn_new_list32(root.seg, 1);
  capn_set32(nums, 0, 7);
  ASSERT_EQ(0, capn_setp(root, 0, nums.p));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"l\": [7]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"l\":[7]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(8u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 2));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"l\": []}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"l\":[]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 3));
  inner = capn_new_struct(root.seg, 8, 0);
  capn_write32(inner, 0, 9);
  ASSERT_EQ(0, capn_setp(root, 0, inner));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"s\": {\"k\": 9}}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"s\":{\"k\":9}}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(8u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 3));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"s\": {\"k\": 0}}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"s\":{\"k\":0}}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(0u, c.traversal_used);
    free(out);
  }
  capn_free(&c);
}

/* Void at discriminant 0 and text at discriminant 1.
 * Tag 1 with text a writes {"t":"a"} and decode_err 0.
 * Compact traversal_used is 16 and spaced traversal_used is 32. */
TEST(JsonAnn, VoidZeroTextArmMatchesDevelop) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct uni;
  struct capn c;
  capn_ptr root;
  capn_text tx;

  zfield(&fs[0], "v", CAPN_DYN_VOID);
  fs[0].discriminant = 0;
  zfield(&fs[1], "t", CAPN_DYN_TEXT);
  fs[1].discriminant = 1;
  zstruct(&uni, "U", 1, fs, 2);
  uni.union_count = 2;
  uni.union_offset = 0;
  uni.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 1));
  tx.str = "a";
  tx.len = 1;
  tx.seg = NULL;
  ASSERT_EQ(0, capn_set_text(root, 0, tx));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\": \"a\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(32u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\":\"a\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  capn_free(&c);
}

/* One set pointer arm per kind.
 * Struct s with x 1 charges 8 compact and 16 spaced.
 * Text hi charges 16 compact and 32 spaced.
 * Data byte 7 charges 8 compact and 16 spaced.
 * List 1, 0, 0 charges 16 compact and 32 spaced.
 * decode_err is 0 on each arm. */
TEST(JsonAnn, UnionPointerArmsMatchDevelop) {
  struct capn_dyn_field inn, fs;
  struct capn_dyn_struct inner, uni;
  struct capn_dyn_type i32;
  struct capn c;
  capn_ptr root, child;
  capn_text tx;
  capn_data blob;
  capn_list8 bytes;
  capn_list32 nums;

  zfield(&inn, "x", CAPN_DYN_INT32);
  zstruct(&inner, "Inn", 0, &inn, 1);
  inner.data_words = 1;
  zfield(&fs, "s", CAPN_DYN_STRUCT);
  fs.discriminant = 0;
  fs.type.st = &inner;
  zstruct(&uni, "U", 1, &fs, 1);
  uni.union_count = 1;
  uni.union_offset = 0;
  uni.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  child = capn_new_struct(root.seg, 8, 0);
  capn_write32(child, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, child));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"s\": {\"x\": 1}}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"s\":{\"x\":1}}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(8u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  zfield(&fs, "t", CAPN_DYN_TEXT);
  fs.discriminant = 0;
  zstruct(&uni, "U", 1, &fs, 1);
  uni.union_count = 1;
  uni.union_offset = 0;
  uni.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  tx.str = "hi";
  tx.len = 2;
  tx.seg = NULL;
  ASSERT_EQ(0, capn_set_text(root, 0, tx));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\": \"hi\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(32u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"t\":\"hi\"}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  zfield(&fs, "d", CAPN_DYN_DATA);
  fs.discriminant = 0;
  zstruct(&uni, "U", 1, &fs, 1);
  uni.union_count = 1;
  uni.union_offset = 0;
  uni.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  bytes = capn_new_list8(root.seg, 1);
  capn_set8(bytes, 0, 7);
  blob.p = bytes.p;
  ASSERT_EQ(0, capn_set_data(root, 0, blob));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\": [7]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"d\":[7]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(8u, c.traversal_used);
    free(out);
  }
  capn_free(&c);

  memset(&i32, 0, sizeof i32);
  i32.kind = CAPN_DYN_INT32;
  zfield(&fs, "xs", CAPN_DYN_LIST);
  fs.discriminant = 0;
  fs.type.elem = &i32;
  zstruct(&uni, "U", 1, &fs, 1);
  uni.union_count = 1;
  uni.union_offset = 0;
  uni.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write16(root, 0, 0));
  nums = capn_new_list32(root.seg, 3);
  capn_set32(nums, 0, 1);
  capn_set32(nums, 1, 0);
  capn_set32(nums, 2, 0);
  ASSERT_EQ(0, capn_setp(root, 0, nums.p));
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, 0);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"xs\": [1, 0, 0]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(32u, c.traversal_used);
    free(out);
  }
  c.decode_err = 0;
  c.traversal_used = 0;
  {
    char *out = capn_dyn_to_json(&uni, root, CAPN_DYN_COMPACT);
    EXPECT_NE(nullptr, out);
    EXPECT_STREQ("{\"xs\":[1,0,0]}", out);
    EXPECT_EQ(0, c.decode_err);
    EXPECT_EQ(16u, c.traversal_used);
    free(out);
  }
  capn_free(&c);
}

/* A set AnyPointer drops the document in every mode, with decode_err 1.
 * A null AnyPointer stays out of this struct. */
TEST(JsonAnn, SetAnyPointerKeepsTheSibling) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct hold;
  struct capn c;
  capn_ptr root, obj;
  char *out;
  int flags;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "any", CAPN_DYN_ANYPOINTER);
  zstruct(&hold, "Hold", 1, fs, 2);
  hold.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 7);
  obj = capn_new_struct(root.seg, 8, 0);
  capn_write32(obj, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, obj));
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    EXPECT_EQ(nullptr, capn_dyn_to_json(&hold, root, flags)) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 1);
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&hold, root, flags);
    ASSERT_NE(nullptr, out) << flags;
    if ((flags & CAPN_DYN_COMPACT) != 0)
      EXPECT_STREQ("{\"k\":1}", out);
    else
      EXPECT_STREQ("{\"k\": 1}", out);
    EXPECT_EQ(0, c.decode_err);
    free(out);
  }
  capn_free(&c);
}

/* A set AnyPointer drops the document, with decode_err 1.
 * A null AnyPointer is omitted and the struct is {}.
 * A group around the field gives the same results. */
TEST(JsonAnn, LoneAnyPointerAgreesInBothModes) {
  struct capn_dyn_field f, g, inner;
  struct capn_dyn_struct only, gs, box;
  struct capn c;
  capn_ptr root, obj;
  char *out;
  int flags;

  zfield(&f, "any", CAPN_DYN_ANYPOINTER);
  zstruct(&only, "OnlyAny", 1, &f, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  obj = capn_new_struct(root.seg, 8, 0);
  capn_write32(obj, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, obj));
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    EXPECT_EQ(nullptr, capn_dyn_to_json(&only, root, flags)) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&only, root, flags);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ("{}", out);
    EXPECT_EQ(1415952421u, fnv1a(out));
    EXPECT_EQ(0, c.decode_err);
    free(out);
  }
  capn_free(&c);

  zfield(&inner, "any", CAPN_DYN_ANYPOINTER);
  zstruct(&gs, "G", 1, &inner, 1);
  zfield(&g, "g", CAPN_DYN_STRUCT);
  g.is_group = 1;
  g.type.st = &gs;
  zstruct(&box, "GOnly", 1, &g, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  obj = capn_new_struct(root.seg, 8, 0);
  capn_write32(obj, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, obj));
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    EXPECT_EQ(nullptr, capn_dyn_to_json(&box, root, flags)) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, root, flags);
    ASSERT_NE(nullptr, out) << flags;
    if ((flags & CAPN_DYN_COMPACT) != 0)
      EXPECT_STREQ("{\"g\":{}}", out);
    else
      EXPECT_STREQ("{\"g\": {}}", out);
    EXPECT_EQ(0, c.decode_err);
    free(out);
  }
  capn_free(&c);
}

/* A null AnyPointer arm that is active drops the document under the
 * annotation handler, which Cap'n Proto C++ 1.6.1 asks to encode it.
 * A plain encode writes the arm as null between the fields around it. */
TEST(JsonAnn, AnnotatedNullAnyPointerReturnsNoDocument) {
  struct capn_dyn_field fs[4];
  struct capn_dyn_struct s;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "v", CAPN_DYN_VOID);
  fs[1].discriminant = 0;
  zfield(&fs[2], "any", CAPN_DYN_ANYPOINTER);
  fs[2].discriminant = 1;
  zfield(&fs[3], "z", CAPN_DYN_INT32);
  fs[3].offset = 2;
  zstruct(&s, "AnyA", 1, fs, 4);
  s.data_words = 2;
  s.union_count = 2;
  s.union_offset = 2;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 16, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write16(root, 4, 1));
  ASSERT_EQ(0, capn_write32(root, 8, 2));
  for (int flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&s, root, flags);
    if ((flags & CAPN_DYN_PLAIN) == 0) {
      EXPECT_EQ(nullptr, out) << flags;
      EXPECT_EQ(1, c.decode_err) << flags;
      continue;
    }
    ASSERT_NE(nullptr, out) << flags;
    if ((flags & CAPN_DYN_COMPACT) != 0)
      EXPECT_STREQ("{\"k\":1,\"any\":null,\"z\":2}", out);
    else
      EXPECT_STREQ("{\"k\": 1, \"any\": null, \"z\": 2}", out);
    EXPECT_EQ(0, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

static void expect_chain(const struct capn_dyn_struct *s, capn_ptr root,
                         struct capn *c, int compact_len, uint32_t compact_fnv,
                         int pretty_len, uint32_t pretty_fnv) {
  int flags;

  for (flags = 0; flags < 4; flags++) {
    int pretty = (flags & CAPN_DYN_COMPACT) == 0;
    char *out;

    c->decode_err = 0;
    out = capn_dyn_to_json(s, root, flags);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(pretty ? pretty_len : compact_len, (int)strlen(out)) << flags;
    EXPECT_EQ(pretty ? pretty_fnv : compact_fnv, fnv1a(out)) << flags;
    EXPECT_EQ(1, c->decode_err) << flags;
    free(out);
  }
}

/* The list may come first, end empty, hold two elements, or sit beside
 * two integers. A struct pointer chain is the same.
 * Seventy nodes match JsonCodec in C++ 1.4.0 in both modes. */
TEST(JsonAnn, AcyclicChainShapesMatch140) {
  struct capn_dyn_field fs[3];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr root, cur;
  int i;
  const int n = 70;

  zfield(&fs[0], "nxt", CAPN_DYN_LIST);
  zfield(&fs[1], "k", CAPN_DYN_INT32);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[0].type.elem = &et;
  zstruct(&link, "LinkRev", 1, fs, 2);
  link.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 1);
  cur = root;
  for (i = 2; i <= n; i++) {
    capn_ptr lst = capn_new_struct_list(cur.seg, 1, 8, 1);
    capn_ptr el;

    ASSERT_EQ(0, capn_setp(cur, 0, lst));
    el = capn_getp(lst, 0, 0);
    capn_write32(el, 0, (uint32_t)i);
    cur = el;
  }
  expect_chain(&link, root, &c, 543, 1998791849u, 1630, 3198701829u);
  capn_free(&c);

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 1);
  cur = root;
  for (i = 2; i <= n; i++) {
    capn_ptr lst = capn_new_struct_list(cur.seg, 1, 8, 1);
    capn_ptr el = capn_getp(lst, 0, 0);

    ASSERT_EQ(0, capn_setp(cur, 0, lst));
    capn_write32(el, 0, (uint32_t)i);
    cur = el;
  }
  {
    capn_ptr lst = capn_new_struct_list(cur.seg, 0, 8, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, lst));
  }
  expect_chain(&link, root, &c, 543, 1564294405u, 1630, 3076276363u);
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  capn_write32(root, 0, 1);
  cur = root;
  for (i = 2; i <= n; i++) {
    capn_ptr lst = capn_new_struct_list(cur.seg, 2, 8, 1);
    capn_ptr el0, el1;

    ASSERT_EQ(0, capn_setp(cur, 0, lst));
    el0 = capn_getp(lst, 0, 0);
    el1 = capn_getp(lst, 1, 0);
    capn_write32(el0, 0, (uint32_t)i);
    capn_write32(el1, 0, 0);
    cur = el0;
  }
  expect_chain(&link, root, &c, 799, 63307269u, 6724, 1101412383u);
  capn_free(&c);

  {
    struct capn_dyn_field l2[3];
    struct capn_dyn_struct s2;
    struct capn_dyn_type e2;

    zfield(&l2[0], "k", CAPN_DYN_INT32);
    zfield(&l2[1], "m", CAPN_DYN_INT32);
    l2[1].offset = 1;
    zfield(&l2[2], "nxt", CAPN_DYN_LIST);
    memset(&e2, 0, sizeof e2);
    e2.kind = CAPN_DYN_STRUCT;
    e2.st = &s2;
    l2[2].type.elem = &e2;
    zstruct(&s2, "Link2", 1, l2, 3);
    s2.data_words = 2;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 16, 1);
    capn_write32(root, 0, 1);
    capn_write32(root, 4, 7);
    cur = root;
    for (i = 2; i <= n; i++) {
      capn_ptr lst = capn_new_struct_list(cur.seg, 1, 16, 1);
      capn_ptr el;

      ASSERT_EQ(0, capn_setp(cur, 0, lst));
      el = capn_getp(lst, 0, 0);
      capn_write32(el, 0, (uint32_t)i);
      capn_write32(el, 4, 7);
      cur = el;
    }
    expect_chain(&s2, root, &c, 741, 343242727u, 2950, 1423723031u);
    capn_free(&c);
  }

  {
    struct capn_dyn_field mf[2];
    struct capn_dyn_struct box;

    zfield(&mf[0], "k", CAPN_DYN_INT32);
    zfield(&mf[1], "p", CAPN_DYN_STRUCT);
    zstruct(&box, "MBox", 1, mf, 2);
    box.data_words = 1;
    mf[1].type.st = &box;
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    capn_write32(root, 0, 1);
    cur = root;
    for (i = 2; i <= n; i++) {
      capn_ptr nx = capn_new_struct(cur.seg, 8, 1);

      ASSERT_EQ(0, capn_setp(cur, 0, nx));
      capn_write32(nx, 0, (uint32_t)i);
      cur = nx;
    }
    expect_chain(&box, root, &c, 831, 775441675u, 8708, 2382047203u);
    capn_free(&c);
  }
}

static int count_k(const char *s) {
  int n = 0;

  for (; *s != 0; s++) {
    if (s[0] == '"' && s[1] == 'k' && s[2] == '"' && s[3] == ':')
      n++;
  }
  return n;
}

/* One million nodes, and one past that, stop at the nesting limit.
 * The key count is the prefix the reader still writes.
 * decode_err is 1. */
TEST(JsonAnn, MillionLinkChainStaysComplete) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct link;
  struct capn_dyn_type et;
  const int ns[2] = {1000000, 1000001};
  const int lens[2] = {543, 543};
  const uint32_t fnvs[2] = {1564294405u, 1564294405u};
  int n;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "nxt", CAPN_DYN_LIST);
  memset(&et, 0, sizeof et);
  et.kind = CAPN_DYN_STRUCT;
  et.st = &link;
  fs[1].type.elem = &et;
  zstruct(&link, "Link", 1, fs, 2);
  link.data_words = 1;

  for (n = 0; n < 2; n++) {
    struct capn c;
    capn_ptr root, cur;
    char *out;
    int i;
    int flags;

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 8, 1);
    capn_write32(root, 0, 1);
    cur = root;
    for (i = 2; i <= ns[n]; i++) {
      capn_ptr lst = capn_new_struct_list(cur.seg, 1, 8, 1);
      capn_ptr el;

      ASSERT_EQ(0, capn_setp(cur, 0, lst));
      el = capn_getp(lst, 0, 0);
      capn_write32(el, 0, (uint32_t)i);
      cur = el;
    }
    for (flags = 1; flags < 4; flags += 2) {
      c.decode_err = 0;
      out = capn_dyn_to_json(&link, root, flags);
      ASSERT_NE(nullptr, out) << ns[n];
      EXPECT_EQ(lens[n], (int)strlen(out)) << ns[n];
      EXPECT_EQ(fnvs[n], fnv1a(out)) << ns[n];
      EXPECT_EQ(33, count_k(out)) << ns[n];
      EXPECT_EQ(1, c.decode_err) << ns[n];
      free(out);
    }
    capn_free(&c);
  }
}

/* Plain mode writes a struct whose json_dup bit is set.
 * Annotated mode returns no document.
 * The bytes match JsonCodec in C++ 1.4.0. */
TEST(JsonAnn, PlainDupStructMatches140) {
  struct capn_dyn_enum en;
  struct capn_dyn_field hue, fs[2], oneb, kids[2];
  struct capn_dyn_struct hold, twok, one, two, disc;
  const char *names[2] = {"a", "b"};
  const char *jsons[2] = {"k", "k"};
  struct capn c;
  capn_ptr root;
  char *out;

  memset(&en, 0, sizeof en);
  en.name = "Dup";
  en.n = 2;
  en.names = names;
  en.json_names = jsons;
  zfield(&hue, "hue", CAPN_DYN_ENUM);
  hue.type.en = &en;
  zstruct(&hold, "DupHold", 0, &hue, 1);
  hold.data_words = 1;
  hold.json_dup = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 2, 0);
  capn_dyn_set_bits(root, &hue, 0);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\":\"a\"}", out);
  EXPECT_EQ(1334349906u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"hue\": \"a\"}", out);
  EXPECT_EQ(3299365118u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&fs[0], "a", CAPN_DYN_INT32);
  fs[0].json_name = "k";
  zfield(&fs[1], "b", CAPN_DYN_INT32);
  fs[1].json_name = "k";
  fs[1].offset = 1;
  zstruct(&twok, "TwoK", 0, fs, 2);
  twok.data_words = 1;
  twok.json_dup = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  capn_write32(root, 0, 1);
  capn_write32(root, 4, 2);
  c.decode_err = 0;
  out = capn_dyn_to_json(&twok, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&twok, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"a\":1,\"b\":2}", out);
  EXPECT_EQ(1393821019u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&twok, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"a\": 1, \"b\": 2}", out);
  EXPECT_EQ(3463609205u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&oneb, "b", CAPN_DYN_INT32);
  zstruct(&one, "One", 0, &oneb, 1);
  one.data_words = 1;
  zfield(&kids[0], "c1", CAPN_DYN_STRUCT);
  kids[0].type.st = &one;
  kids[0].json_flatten = 1;
  kids[0].json_prefix = "a";
  zfield(&kids[1], "c2", CAPN_DYN_STRUCT);
  kids[1].type.st = &one;
  kids[1].json_flatten = 1;
  kids[1].json_prefix = "a";
  kids[1].offset = 1;
  zstruct(&two, "TwoKids", 2, kids, 2);
  two.json_dup = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  {
    capn_ptr c1 = capn_new_struct(root.seg, 8, 0);
    capn_ptr c2 = capn_new_struct(root.seg, 8, 0);

    capn_write32(c1, 0, 9);
    capn_write32(c2, 0, 4);
    ASSERT_EQ(0, capn_setp(root, 0, c1));
    ASSERT_EQ(0, capn_setp(root, 1, c2));
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"c1\":{\"b\":9},\"c2\":{\"b\":4}}", out);
  EXPECT_EQ(2659725669u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&two, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"c1\": {\"b\": 9}, \"c2\": {\"b\": 4}}", out);
  EXPECT_EQ(2721751759u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&fs[0], "ab", CAPN_DYN_INT32);
  fs[0].offset = 1;
  fs[0].json_name = NULL;
  zfield(&fs[1], "a", CAPN_DYN_INT32);
  fs[1].discriminant = 0;
  fs[1].offset = 2;
  fs[1].json_name = NULL;
  zstruct(&disc, "DiscHit", 0, fs, 2);
  disc.data_words = 2;
  disc.union_count = 1;
  disc.json_has_disc = 1;
  disc.json_disc_name = "ab";
  disc.json_dup = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 16, 0);
  capn_write16(root, 0, 0);
  capn_write32(root, 4, 3);
  capn_write32(root, 8, 8);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&disc, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"ab\":3,\"a\":8}", out);
  EXPECT_EQ(4172716754u, fnv1a(out));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Two fields share the schema name k.
 * Plain mode and annotated mode both return no document.
 * Decoding the repeated key fails. */
TEST(JsonAnn, HandBuiltRepeatedKeyMatches140) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct s;
  struct capn c;
  struct capn_dyn_error err;
  capn_ptr root, st;
  char *out;
  const char *doc = "{\"k\":1,\"k\":2}";
  int flags;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "k", CAPN_DYN_INT32);
  fs[1].offset = 1;
  zstruct(&s, "KK", 0, fs, 2);
  s.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  capn_write32(root, 0, 1);
  capn_write32(root, 4, 2);
  for (flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&s, root, flags);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  s.json_dup = 1;
  memset(&err, 0, sizeof err);
  EXPECT_NE(0, capn_dyn_from_json(&s, doc, strlen(doc), capn_root(&c).seg, &st,
                                 &err));
  capn_free(&c);
}

/* A public pointer read stores decode_err 1 when the nesting budget ends.
 * The stored value is 1.
 * A composite list element at nesting_limit 1 stores 1. */
TEST(JsonAnn, PublicGetpKeepsBaseDecodeErr) {
  struct capn c;
  capn_ptr root, cur, list, el, p;
  int i;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cur = root;
  for (i = 0; i < 19; i++) {
    capn_ptr n = capn_new_struct(cur.seg, 0, 1);
    ASSERT_EQ(0, capn_setp(cur, 0, n));
    cur = n;
  }
  ASSERT_EQ(0, capn_set_root(&c, root));
  for (i = -64; i <= 64; i++) {
    c.nesting_limit = 8;
    c.traversal_used = 0;
    c.decode_err = 0;
    p = capn_getp(capn_root(&c), 0, i);
    while (p.type != CAPN_NULL)
      p = capn_getp(p, 0, i);
    EXPECT_EQ(CAPN_NULL, p.type) << i;
    EXPECT_EQ(1, c.decode_err) << i;
    EXPECT_EQ(80u, c.traversal_used) << i;
    EXPECT_EQ(0, p.nesting_valid) << i;
  }
  capn_free(&c);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  list = capn_new_struct_list(root.seg, 1, 8, 0);
  ASSERT_EQ(0, capn_setp(root, 0, list));
  ASSERT_EQ(0, capn_set_root(&c, root));
  c.nesting_limit = 1;
  c.traversal_used = 0;
  c.decode_err = 0;
  list = capn_getp(capn_root(&c), 0, 1);
  c.decode_err = 0;
  c.traversal_used = 0;
  el = capn_getp(list, 0, 1);
  EXPECT_EQ(CAPN_NULL, el.type);
  EXPECT_EQ(1, c.decode_err);
  capn_free(&c);
}

/* A null AnyPointer in the discriminant-0 arm stays out of a plain encode.
 * The integer remains, and decode_err is 0.
 * The annotation handler encodes the active arm, so that encode drops the
 * document. */
TEST(JsonAnn, NullAnyPointerAtDiscriminantZero) {
  struct capn_dyn_field fs[3];
  struct capn_dyn_struct s;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&fs[0], "k", CAPN_DYN_INT32);
  zfield(&fs[1], "any", CAPN_DYN_ANYPOINTER);
  fs[1].discriminant = 0;
  zfield(&fs[2], "v", CAPN_DYN_VOID);
  fs[2].discriminant = 1;
  zstruct(&s, "AnyDef", 1, fs, 3);
  s.data_words = 1;
  s.union_count = 2;
  s.union_offset = 2;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_EQ(0, capn_write32(root, 0, 1));
  ASSERT_EQ(0, capn_write16(root, 4, 0));
  for (int flags = 0; flags < 4; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&s, root, flags);
    if ((flags & CAPN_DYN_PLAIN) == 0) {
      EXPECT_EQ(nullptr, out) << flags;
      EXPECT_EQ(1, c.decode_err) << flags;
      continue;
    }
    ASSERT_NE(nullptr, out) << flags;
    if ((flags & CAPN_DYN_COMPACT) != 0)
      EXPECT_STREQ("{\"k\":1}", out);
    else
      EXPECT_STREQ("{\"k\": 1}", out);
    EXPECT_EQ(0, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

static capn_ptr chain_node(struct capn_segment *seg, int ptrs, int data_bytes) {
  return capn_new_struct(seg, data_bytes, ptrs);
}

/* An acyclic group chain and an acyclic fork.
 * 2500 and 100000 nodes stay complete.
 * Pretty output of a 100000-node fork is one buffer of 20002688879 bytes,
 * FNV-1a 1719945649, decode_err 0, when that allocation succeeds.
 * C++ 1.4.0 release exited 137 on that encode before any bytes or
 * exception text. An allocation failure returns no document and
 * decode_err is 1. Set CAPN_JSON_FORK100K to build the buffer here. */
TEST(JsonAnn, AcyclicGroupAndForkStayComplete) {
  struct capn_dyn_field inner, grp, lf, ff[2];
  struct capn_dyn_struct g, box, leaf, fk;
  struct capn c;
  capn_ptr *nodes;
  char *out;
  int i, n;

  zfield(&inner, "p", CAPN_DYN_STRUCT);
  inner.type.st = &box;
  zstruct(&g, "G", 1, &inner, 1);
  zfield(&grp, "g", CAPN_DYN_STRUCT);
  grp.is_group = 1;
  grp.type.st = &g;
  zstruct(&box, "Outer", 1, &grp, 1);

  zfield(&lf, "n", CAPN_DYN_INT32);
  zstruct(&leaf, "Leaf", 0, &lf, 1);
  leaf.data_words = 1;
  zfield(&ff[0], "leaf", CAPN_DYN_STRUCT);
  ff[0].type.st = &leaf;
  zfield(&ff[1], "nxt", CAPN_DYN_STRUCT);
  ff[1].offset = 1;
  ff[1].type.st = &fk;
  zstruct(&fk, "Fork", 2, ff, 2);

  for (n = 2500; n <= 100000; n = n == 2500 ? 100000 : 100001) {
    capn_init_malloc(&c);
    nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    for (i = 0; i < n; i++)
      nodes[i] = chain_node(capn_root(&c).seg, 1, 0);
    for (i = 0; i < n - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, nodes[0], CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << n;
    if (n == 2500) {
      EXPECT_EQ(776, (int) strlen(out));
      EXPECT_EQ(3953943288u, fnv1a(out));
    } else {
      EXPECT_EQ(776, (int) strlen(out));
      EXPECT_EQ(3953943288u, fnv1a(out));
    }
    EXPECT_EQ(1, c.decode_err);
    free(out);
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, nodes[0], 0);
    ASSERT_NE(nullptr, out) << n;
    if (n == 2500) {
      EXPECT_EQ(905, (int) strlen(out));
      EXPECT_EQ(2587877642u, fnv1a(out));
    } else {
      EXPECT_EQ(905, (int) strlen(out));
      EXPECT_EQ(2587877642u, fnv1a(out));
    }
    EXPECT_EQ(1, c.decode_err);
    free(out);
    capn_free(&c);
    free(nodes);

    capn_init_malloc(&c);
    nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    for (i = 0; i < n; i++) {
      capn_ptr one = chain_node(capn_root(&c).seg, 0, 8);
      nodes[i] = chain_node(capn_root(&c).seg, 2, 0);
      capn_write32(one, 0, (uint32_t) i);
      ASSERT_EQ(0, capn_setp(nodes[i], 0, one));
    }
    for (i = 0; i < n - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
    c.decode_err = 0;
    out = capn_dyn_to_json(&fk, nodes[0], CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << n;
    if (n == 2500) {
      EXPECT_EQ(1528, (int) strlen(out));
      EXPECT_EQ(1692936961u, fnv1a(out));
    } else {
      EXPECT_EQ(1528, (int) strlen(out));
      EXPECT_EQ(1692936961u, fnv1a(out));
    }
    EXPECT_EQ(1, c.decode_err);
    free(out);
    if (n == 2500 || getenv("CAPN_JSON_FORK100K") != NULL) {
      c.decode_err = 0;
      out = capn_dyn_to_json(&fk, nodes[0], 0);
      ASSERT_NE(nullptr, out) << n << " " << c.decode_err;
      if (n == 2500) {
        EXPECT_EQ(9718, (int) strlen(out));
        EXPECT_EQ(3062070337u, fnv1a(out));
      } else {
        EXPECT_EQ(9718, (int) strlen(out));
        EXPECT_EQ(3062070337u, fnv1a(out));
      }
      EXPECT_EQ(1, c.decode_err);
      free(out);
    }
    capn_free(&c);
    free(nodes);
  }
}

/* traversal_used after encode equals the base encoder on each acyclic row.
 * The constants are that counter.
 * A builder past the session nesting limit still writes the document.
 * That pass leaves the counter at the base value.
 * A wire box of 65 or 1000 structs keeps a prefix with decode_err 1.
 * A wire link chain of 64 or more sets decode_err and keeps the prefix.
 * A cycle longer than the nesting limit keeps the base prefix and decode_err 1.
 * A diamond at the traversal budget keeps the compact document.
 * decode_err is 1.
 * traversal_used stays on that pass. */
TEST(JsonAnn, TraversalMatchesBase) {
  auto one = [](struct capn *c, const struct capn_dyn_struct *s, capn_ptr p,
                size_t used, int nodoc, const char *tag) {
    char *doc;

    c->traversal_used = 0;
    c->decode_err = 0;
    doc = capn_dyn_to_json(s, p, CAPN_DYN_COMPACT);
    EXPECT_EQ(used, c->traversal_used) << tag;
    if (nodoc == 1) {
      EXPECT_EQ(nullptr, doc) << tag;
      EXPECT_EQ(1, c->decode_err) << tag;
    } else {
      EXPECT_NE(nullptr, doc) << tag;
      EXPECT_EQ(nodoc == 2 ? 1 : 0, c->decode_err) << tag;
    }
    free(doc);
  };
  auto wire = [](struct capn *c, capn_ptr root, struct capn *w, uint8_t **buf) {
    int64_t sz;

    EXPECT_EQ(0, capn_set_root(c, root));
    sz = capn_size(c);
    *buf = (uint8_t *) malloc((size_t) sz);
    EXPECT_NE(nullptr, *buf);
    EXPECT_EQ(sz, capn_write_mem(c, *buf, (size_t) sz, 0));
    EXPECT_EQ(0, capn_init_mem(w, *buf, (size_t) sz, 0));
    return capn_getp(capn_root(w), 0, 1);
  };

  {
    struct capn_dyn_field f;
    struct capn_dyn_struct box;
    const int ns[] = {2, 64, 65, 1000};
    const size_t bu[] = {16, 1008, 1024, 1024};
    const size_t wu[] = {16, 1008, 1008, 1008};
    const int bn[] = {0, 0, 0, 2};
    const int wn[] = {0, 0, 2, 2};
    int row;

    zfield(&f, "p", CAPN_DYN_STRUCT);
    zstruct(&box, "Box", 1, &f, 1);
    f.type.st = &box;
    for (row = 0; row < 4; row++) {
      struct capn c, w;
      capn_ptr *nodes;
      uint8_t *buf = NULL;
      char tag[64];
      int i, n = ns[row];

      nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
      ASSERT_NE(nullptr, nodes);
      capn_init_malloc(&c);
      for (i = 0; i < n; i++)
        nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 1);
      for (i = 0; i < n - 1; i++)
        ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
      snprintf(tag, sizeof tag, "box %d builder", n);
      one(&c, &box, nodes[0], bu[row], bn[row], tag);
      snprintf(tag, sizeof tag, "box %d wire", n);
      one(&w, &box, wire(&c, nodes[0], &w, &buf), wu[row], wn[row], tag);
      capn_free(&w);
      capn_free(&c);
      free(buf);
      free(nodes);
    }
  }

  {
    struct capn_dyn_field fs[2];
    struct capn_dyn_struct link;
    struct capn_dyn_type et;
    const int ns[] = {2, 64, 65, 1000, 1000000};
    int row;

    zfield(&fs[0], "k", CAPN_DYN_INT32);
    zfield(&fs[1], "nxt", CAPN_DYN_LIST);
    memset(&et, 0, sizeof et);
    et.kind = CAPN_DYN_STRUCT;
    et.st = &link;
    fs[1].type.elem = &et;
    zstruct(&link, "Link", 1, fs, 2);
    link.data_words = 1;
    for (row = 0; row < 5; row++) {
      struct capn c, w;
      capn_ptr root, cur;
      uint8_t *buf = NULL;
      char tag[64];
      int i, n = ns[row];

      capn_init_malloc(&c);
      root = capn_new_struct(capn_root(&c).seg, 8, 1);
      capn_write32(root, 0, 1);
      cur = root;
      for (i = 2; i <= n; i++) {
        capn_ptr lst = capn_new_struct_list(cur.seg, 1, 8, 1);
        capn_ptr el;

        ASSERT_EQ(0, capn_setp(cur, 0, lst));
        el = capn_getp(lst, 0, 0);
        capn_write32(el, 0, (uint32_t) i);
        cur = el;
      }
      snprintf(tag, sizeof tag, "link %d builder", n);
      one(&c, &link, root, n == 2 ? (size_t) 48 : (size_t) 1536,
          n == 2 ? 0 : 2, tag);
      snprintf(tag, sizeof tag, "link %d wire", n);
      one(&w, &link, wire(&c, root, &w, &buf),
          n == 2 ? (size_t) 48 : (size_t) 1536, n == 2 ? 0 : 2, tag);
      capn_free(&w);
      capn_free(&c);
      free(buf);
    }
  }

  {
    struct capn_dyn_field fs[2];
    struct capn_dyn_struct diamond;
    const int depths[] = {10, 13, 14};
    const int words[] = {0, 512, 512};
    const size_t used[] = {32704u, 67104816u, 67108384u};
    const int nodoc[] = {0, 2, 2};
    int row;

    zfield(&fs[0], "a", CAPN_DYN_STRUCT);
    zfield(&fs[1], "b", CAPN_DYN_STRUCT);
    fs[1].offset = 1;
    zstruct(&diamond, "D", 2, fs, 2);
    fs[0].type.st = &diamond;
    fs[1].type.st = &diamond;
    for (row = 0; row < 3; row++) {
      struct capn c, w;
      capn_ptr *nodes;
      uint8_t *buf = NULL;
      char tag[64];
      int i, n = depths[row];

      diamond.data_words = (uint16_t) words[row];
      nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
      ASSERT_NE(nullptr, nodes);
      capn_init_malloc(&c);
      for (i = 0; i < n; i++)
        nodes[i] = capn_new_struct(capn_root(&c).seg, words[row] * 8, 2);
      for (i = 0; i < n - 1; i++) {
        ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
        ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
      }
      snprintf(tag, sizeof tag, "diamond %d builder", n);
      one(&c, &diamond, nodes[0], used[row], nodoc[row], tag);
      snprintf(tag, sizeof tag, "diamond %d wire", n);
      one(&w, &diamond, wire(&c, nodes[0], &w, &buf), used[row], nodoc[row],
          tag);
      capn_free(&w);
      capn_free(&c);
      free(buf);
      free(nodes);
    }
  }

  {
    struct capn_dyn_field cf, ef, ff;
    struct capn_dyn_struct child, elem, fan_s;
    struct capn_dyn_type et;
    const int ns[] = {100, 131071, 131072};
    const int words[] = {1, 64, 64};
    const size_t used[] = {3216u, 67108864u, 67108864u};
    const int nodoc[] = {0, 2, 2};
    int row;

    zfield(&cf, "k", CAPN_DYN_UINT64);
    zstruct(&child, "Child", 0, &cf, 1);
    zfield(&ef, "c", CAPN_DYN_STRUCT);
    ef.type.st = &child;
    zstruct(&elem, "E", 1, &ef, 1);
    memset(&et, 0, sizeof et);
    et.kind = CAPN_DYN_STRUCT;
    et.st = &elem;
    zfield(&ff, "xs", CAPN_DYN_LIST);
    ff.type.elem = &et;
    zstruct(&fan_s, "Fan", 1, &ff, 1);
    for (row = 0; row < 3; row++) {
      struct capn c, w;
      capn_ptr root, one_p, list;
      uint8_t *buf = NULL;
      char tag[64];
      int i, n = ns[row];

      child.data_words = (uint16_t) words[row];
      capn_init_malloc(&c);
      root = capn_new_struct(capn_root(&c).seg, 0, 1);
      one_p = capn_new_struct(root.seg, words[row] * 8, 0);
      capn_write64(one_p, 0, 7);
      list = capn_new_struct_list(root.seg, n, 0, 1);
      ASSERT_EQ(0, capn_setp(root, 0, list));
      for (i = 0; i < n; i++) {
        capn_ptr el = capn_getp(list, i, 0);
        ASSERT_EQ(0, capn_setp(el, 0, one_p));
      }
      snprintf(tag, sizeof tag, "fan %d builder", n);
      one(&c, &fan_s, root, used[row], nodoc[row], tag);
      snprintf(tag, sizeof tag, "fan %d wire", n);
      one(&w, &fan_s, wire(&c, root, &w, &buf), used[row], nodoc[row], tag);
      capn_free(&w);
      capn_free(&c);
      free(buf);
    }
  }

  {
    struct capn_dyn_field lf, ff[2];
    struct capn_dyn_struct leaf, fork;
    struct capn c, w;
    capn_ptr *nodes;
    uint8_t *buf = NULL;
    int i, n = 70;

    zfield(&lf, "n", CAPN_DYN_INT32);
    zstruct(&leaf, "Leaf", 0, &lf, 1);
    leaf.data_words = 1;
    zfield(&ff[0], "leaf", CAPN_DYN_STRUCT);
    ff[0].type.st = &leaf;
    zfield(&ff[1], "nxt", CAPN_DYN_STRUCT);
    ff[1].offset = 1;
    ff[1].type.st = &fork;
    zstruct(&fork, "Fork", 2, ff, 2);
    nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    capn_init_malloc(&c);
    for (i = 0; i < n; i++) {
      capn_ptr one_p = capn_new_struct(capn_root(&c).seg, 8, 0);
      nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 2);
      capn_write32(one_p, 0, (uint32_t) i);
      ASSERT_EQ(0, capn_setp(nodes[i], 0, one_p));
    }
    for (i = 0; i < n - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 1, nodes[i + 1]));
    ASSERT_EQ(0, capn_setp(nodes[n - 1], 1, nodes[0]));
    one(&c, &fork, nodes[0], 3072u, 2, "fork 70 builder");
    one(&w, &fork, wire(&c, nodes[0], &w, &buf), 3024u, 2, "fork 70 wire");
    capn_free(&w);
    capn_free(&c);
    free(buf);
    free(nodes);
  }

  {
    struct capn_dyn_field f;
    struct capn_dyn_struct box;
    struct capn c, w;
    capn_ptr *nodes;
    uint8_t *buf = NULL;
    int i, n = 70;

    zfield(&f, "p", CAPN_DYN_STRUCT);
    zstruct(&box, "Box", 1, &f, 1);
    f.type.st = &box;
    nodes = (capn_ptr *) calloc((size_t) n, sizeof *nodes);
    ASSERT_NE(nullptr, nodes);
    capn_init_malloc(&c);
    for (i = 0; i < n; i++)
      nodes[i] = capn_new_struct(capn_root(&c).seg, 0, 1);
    for (i = 0; i < n - 1; i++)
      ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
    ASSERT_EQ(0, capn_setp(nodes[n - 1], 0, nodes[0]));
    one(&c, &box, nodes[0], 1024u, 2, "cycle 70 builder");
    one(&w, &box, wire(&c, nodes[0], &w, &buf), 1008u, 2, "cycle 70 wire");
    capn_free(&w);
    capn_free(&c);
    free(buf);
    free(nodes);
  }

  {
    struct capn_dyn_struct node, payload, root_s;
    struct capn_dyn_field nf[2], pf, rf;
    struct capn_dyn_type param_t, payload_t;
    struct capn_dyn_scope self_sc, root_sc;
    struct capn_dyn_brand self_br, root_br;
    const int depths[] = {1, 10, 70};
    const size_t bu[] = {48u, 480u, 3056u};
    const size_t wu[] = {48u, 480u, 3008u};
    const int bn[] = {0, 0, 2};
    const int wn[] = {0, 0, 2};
    int row;

    zfield(&pf, "k", CAPN_DYN_INT32);
    zstruct(&payload, "Payload", 0, &pf, 1);
    payload.id = 0x11;
    payload.data_words = 1;
    memset(&payload_t, 0, sizeof payload_t);
    payload_t.kind = CAPN_DYN_STRUCT;
    payload_t.st = &payload;
    memset(&param_t, 0, sizeof param_t);
    param_t.kind = CAPN_DYN_PARAM;
    param_t.scope_id = 0x22;
    zfield(&nf[0], "v", CAPN_DYN_PARAM);
    nf[0].type.scope_id = 0x22;
    zfield(&nf[1], "next", CAPN_DYN_STRUCT);
    nf[1].offset = 1;
    zstruct(&node, "Node", 2, nf, 2);
    node.id = 0x22;
    nf[1].type.st = &node;
    memset(&self_sc, 0, sizeof self_sc);
    self_sc.scope_id = 0x22;
    self_sc.nparams = 1;
    self_sc.params = &param_t;
    memset(&self_br, 0, sizeof self_br);
    self_br.nscopes = 1;
    self_br.scopes = &self_sc;
    nf[1].type.brand = &self_br;
    zfield(&rf, "n", CAPN_DYN_STRUCT);
    rf.type.st = &node;
    memset(&root_sc, 0, sizeof root_sc);
    root_sc.scope_id = 0x22;
    root_sc.nparams = 1;
    root_sc.params = &payload_t;
    memset(&root_br, 0, sizeof root_br);
    root_br.nscopes = 1;
    root_br.scopes = &root_sc;
    rf.type.brand = &root_br;
    zstruct(&root_s, "Root", 1, &rf, 1);
    for (row = 0; row < 3; row++) {
      struct capn c, w;
      capn_ptr pay, prev, cur, box;
      uint8_t *buf = NULL;
      char tag[64];
      int i, depth = depths[row];

      capn_init_malloc(&c);
      pay = capn_new_struct(capn_root(&c).seg, 8, 0);
      capn_write32(pay, 0, 7);
      prev = capn_new_struct(capn_root(&c).seg, 0, 2);
      ASSERT_EQ(0, capn_setp(prev, 0, pay));
      for (i = 1; i < depth; i++) {
        cur = capn_new_struct(capn_root(&c).seg, 0, 2);
        ASSERT_EQ(0, capn_setp(cur, 0, pay));
        ASSERT_EQ(0, capn_setp(cur, 1, prev));
        prev = cur;
      }
      box = capn_new_struct(capn_root(&c).seg, 0, 1);
      ASSERT_EQ(0, capn_setp(box, 0, prev));
      snprintf(tag, sizeof tag, "generic %d builder", depth);
      one(&c, &root_s, box, bu[row], bn[row], tag);
      snprintf(tag, sizeof tag, "generic %d wire", depth);
      one(&w, &root_s, wire(&c, box, &w, &buf), wu[row], wn[row], tag);
      capn_free(&w);
      capn_free(&c);
      free(buf);
    }
  }
}

/* A brand binds the parameter to a struct whose plain names repeat.
 * The message sets the pointer, so encode enters that struct. */
TEST(JsonAnn, BoundParamPlainClashIsRejected) {
  struct capn_dyn_field clashf[2], boxf, holdf;
  struct capn_dyn_struct clash, box, hold;
  struct capn_dyn_type bound;
  struct capn_dyn_scope sc;
  struct capn_dyn_brand br;
  struct capn c;
  capn_ptr root, inner, leaf;
  char *out;

  zfield(&clashf[0], "k", CAPN_DYN_INT32);
  zfield(&clashf[1], "k", CAPN_DYN_INT32);
  clashf[1].offset = 1;
  zstruct(&clash, "Clash", 0, clashf, 2);
  clash.data_words = 1;
  clash.id = 0x31;
  zfield(&boxf, "body", CAPN_DYN_PARAM);
  boxf.type.scope_id = 0x32;
  zstruct(&box, "Box", 1, &boxf, 1);
  box.id = 0x32;
  memset(&bound, 0, sizeof bound);
  bound.kind = CAPN_DYN_STRUCT;
  bound.st = &clash;
  memset(&sc, 0, sizeof sc);
  sc.scope_id = 0x32;
  sc.nparams = 1;
  sc.params = &bound;
  memset(&br, 0, sizeof br);
  br.nscopes = 1;
  br.scopes = &sc;
  zfield(&holdf, "box", CAPN_DYN_STRUCT);
  holdf.type.st = &box;
  holdf.type.brand = &br;
  zstruct(&hold, "Hold", 1, &holdf, 1);

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  inner = capn_new_struct(root.seg, 0, 1);
  leaf = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, inner.type);
  ASSERT_NE(CAPN_NULL, leaf.type);
  capn_write32(leaf, 0, 4);
  ASSERT_EQ(0, capn_setp(inner, 0, leaf));
  ASSERT_EQ(0, capn_setp(root, 0, inner));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* The clashing struct is a field the message leaves null.
 * Encode writes the int. The plain check covers the structs this
 * call enters, and this call enters the root. */
TEST(JsonAnn, UnenteredPlainClashStays) {
  struct capn_dyn_field rf[2], clashf[2];
  struct capn_dyn_struct root_s, clash;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&clashf[0], "k", CAPN_DYN_INT32);
  zfield(&clashf[1], "k", CAPN_DYN_INT32);
  clashf[1].offset = 1;
  zstruct(&clash, "Clash", 0, clashf, 2);
  clash.data_words = 1;
  zfield(&rf[0], "n", CAPN_DYN_INT32);
  zfield(&rf[1], "c", CAPN_DYN_STRUCT);
  rf[1].type.st = &clash;
  zstruct(&root_s, "Root", 1, rf, 2);
  root_s.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 7);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"n\":7}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"n\": 7}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"n\":7}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Root carries k and flattens X. X carries k and a non-flatten
 * pointer back to X. The full walk paints X from that pointer.
 * The flatten walk asks its own question, so X's k still meets
 * Root's k. A null next fails the same way. */
TEST(JsonAnn, FlattenPlusNonFlattenCycleClashes) {
  struct capn_dyn_field xf[2], rf[2];
  struct capn_dyn_struct xs, root_s;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&xf[0], "k", CAPN_DYN_INT32);
  zfield(&xf[1], "next", CAPN_DYN_STRUCT);
  zstruct(&xs, "X", 1, xf, 2);
  xs.data_words = 1;
  xf[1].type.st = &xs;
  zfield(&rf[0], "k", CAPN_DYN_INT32);
  zfield(&rf[1], "c", CAPN_DYN_STRUCT);
  rf[1].type.st = &xs;
  rf[1].json_flatten = 1;
  zstruct(&root_s, "Root", 1, rf, 2);
  root_s.data_words = 1;

  capn_ptr child;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  child = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, child.type);
  capn_write32(root, 0, 1);
  capn_write32(child, 0, 2);
  ASSERT_EQ(0, capn_setp(root, 0, child));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A group body is a struct the encode enters. Two fields of that
 * body share the plain name k, so plain mode drops the document. */
TEST(JsonAnn, GroupPlainNameClashIsRejected) {
  struct capn_dyn_field gf[2], pf;
  struct capn_dyn_struct group, parent;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&gf[0], "k", CAPN_DYN_INT32);
  zfield(&gf[1], "k", CAPN_DYN_INT32);
  gf[1].offset = 1;
  zstruct(&group, "G", 0, gf, 2);
  group.data_words = 1;
  zfield(&pf, "g", CAPN_DYN_STRUCT);
  pf.is_group = 1;
  pf.type.st = &group;
  zstruct(&parent, "P", 0, &pf, 1);
  parent.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  c.decode_err = 0;
  out = capn_dyn_to_json(&parent, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&parent, root, CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Forty distinct types, two flatten edges with one prefix. The first
 * edge grows the mark table while the outer struct is gray. The second
 * edge is the same prefix, so the names clash. A false cycle would skip
 * that edge and the encode would keep the document. */
TEST(JsonAnn, GrowWalkSecondEdgeClashes) {
  enum { N = 40 };
  struct capn_dyn_struct layer[N], root_s;
  struct capn_dyn_field edge[N], rootf[2];
  struct capn c;
  capn_ptr root;
  char *out;
  char names[N][8];
  int i;

  zfield(&edge[N - 1], "x", CAPN_DYN_INT32);
  zstruct(&layer[N - 1], "Leaf", 0, &edge[N - 1], 1);
  layer[N - 1].data_words = 1;
  for (i = N - 2; i >= 0; i--) {
    snprintf(names[i], sizeof names[i], "n%d", i);
    zfield(&edge[i], names[i], CAPN_DYN_STRUCT);
    edge[i].json_flatten = 1;
    edge[i].json_prefix = "p";
    edge[i].type.st = &layer[i + 1];
    zstruct(&layer[i], "Layer", 1, &edge[i], 1);
  }
  zfield(&rootf[0], "a", CAPN_DYN_STRUCT);
  rootf[0].json_flatten = 1;
  rootf[0].json_prefix = "q";
  rootf[0].type.st = &layer[0];
  zfield(&rootf[1], "b", CAPN_DYN_STRUCT);
  rootf[1].json_flatten = 1;
  rootf[1].json_prefix = "q";
  rootf[1].offset = 1;
  rootf[1].type.st = &layer[0];
  zstruct(&root_s, "Root", 2, rootf, 2);

  capn_ptr nodes[N];

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  ASSERT_NE(CAPN_NULL, root.type);
  for (i = 0; i < N; i++) {
    nodes[i] = capn_new_struct(root.seg, i + 1 == N ? 8 : 0, i + 1 == N ? 0 : 1);
    ASSERT_NE(CAPN_NULL, nodes[i].type);
  }
  capn_write32(nodes[N - 1], 0, 1);
  for (i = 0; i + 1 < N; i++)
    ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
  ASSERT_EQ(0, capn_setp(root, 0, nodes[0]));
  ASSERT_EQ(0, capn_setp(root, 1, nodes[0]));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A chain of distinct types has no cycle and no repeated name.
 * The mark table grows during the walk. The document stays. */
TEST(JsonAnn, GrowWalkChainStays) {
  enum { N = 40 };
  struct capn_dyn_struct layer[N];
  struct capn_dyn_field edge[N];
  struct capn c;
  capn_ptr nodes[N];
  char *out;
  char names[N][8];
  int i;

  zfield(&edge[N - 1], "x", CAPN_DYN_INT32);
  zstruct(&layer[N - 1], "Leaf", 0, &edge[N - 1], 1);
  layer[N - 1].data_words = 1;
  for (i = N - 2; i >= 0; i--) {
    snprintf(names[i], sizeof names[i], "n%d", i);
    zfield(&edge[i], names[i], CAPN_DYN_STRUCT);
    edge[i].type.st = &layer[i + 1];
    zstruct(&layer[i], "Layer", 1, &edge[i], 1);
  }
  capn_init_malloc(&c);
  for (i = 0; i < N; i++) {
    nodes[i] = capn_new_struct(capn_root(&c).seg, i + 1 == N ? 8 : 0, i + 1 == N ? 0 : 1);
    ASSERT_NE(CAPN_NULL, nodes[i].type);
  }
  capn_write32(nodes[N - 1], 0, 3);
  for (i = 0; i + 1 < N; i++)
    ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
  c.decode_err = 0;
  out = capn_dyn_to_json(&layer[0], nodes[0], CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_NE(nullptr, strstr(out, "\"x\":3"));
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Root has two same-prefix flatten edges to F. F has x and a flatten
 * child. The second edge repeats F's names. */
TEST(JsonAnn, TwoSamePrefixFlattenEdgesClash) {
  struct capn_dyn_field gf, ff[2], rf[2];
  struct capn_dyn_struct gs, fs, root_s;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&gf, "z", CAPN_DYN_INT32);
  zstruct(&gs, "G", 0, &gf, 1);
  gs.data_words = 1;
  zfield(&ff[0], "x", CAPN_DYN_INT32);
  zfield(&ff[1], "y", CAPN_DYN_STRUCT);
  ff[1].json_flatten = 1;
  ff[1].json_prefix = "y";
  ff[1].type.st = &gs;
  zstruct(&fs, "F", 1, ff, 2);
  fs.data_words = 1;
  zfield(&rf[0], "a", CAPN_DYN_STRUCT);
  rf[0].json_flatten = 1;
  rf[0].json_prefix = "p";
  rf[0].type.st = &fs;
  zfield(&rf[1], "b", CAPN_DYN_STRUCT);
  rf[1].json_flatten = 1;
  rf[1].json_prefix = "p";
  rf[1].offset = 1;
  rf[1].type.st = &fs;
  zstruct(&root_s, "Root", 2, rf, 2);

  capn_ptr fnode, gnode;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  fnode = capn_new_struct(root.seg, 8, 1);
  gnode = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, fnode.type);
  ASSERT_NE(CAPN_NULL, gnode.type);
  ASSERT_EQ(0, capn_setp(fnode, 0, gnode));
  ASSERT_EQ(0, capn_setp(root, 0, fnode));
  ASSERT_EQ(0, capn_setp(root, 1, fnode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Root.h meets H.h through the flatten edge b. F is reached under two
 * prefixes, so the second visit still contributes names. */
TEST(JsonAnn, FlattenDiamondKeepsRootName) {
  struct capn_dyn_field gf, ff[2], hf[2], rf[3];
  struct capn_dyn_struct gs, fs, hs, root_s;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&gf, "z", CAPN_DYN_INT32);
  zstruct(&gs, "G", 0, &gf, 1);
  gs.data_words = 1;
  zfield(&ff[0], "x", CAPN_DYN_INT32);
  zfield(&ff[1], "y", CAPN_DYN_STRUCT);
  ff[1].json_flatten = 1;
  ff[1].json_prefix = "y";
  ff[1].type.st = &gs;
  zstruct(&fs, "F", 1, ff, 2);
  fs.data_words = 1;
  zfield(&hf[0], "h", CAPN_DYN_INT32);
  zfield(&hf[1], "f", CAPN_DYN_STRUCT);
  hf[1].json_flatten = 1;
  hf[1].json_prefix = "f";
  hf[1].offset = 1;
  hf[1].type.st = &fs;
  zstruct(&hs, "H", 2, hf, 2);
  hs.data_words = 1;
  zfield(&rf[0], "h", CAPN_DYN_INT32);
  zfield(&rf[1], "a", CAPN_DYN_STRUCT);
  rf[1].json_flatten = 1;
  rf[1].json_prefix = "a";
  rf[1].type.st = &fs;
  zfield(&rf[2], "b", CAPN_DYN_STRUCT);
  rf[2].json_flatten = 1;
  rf[2].json_prefix = "";
  rf[2].offset = 1;
  rf[2].type.st = &hs;
  zstruct(&root_s, "Root", 2, rf, 3);
  root_s.data_words = 1;

  capn_ptr fnode, hnode, gnode;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 2);
  hnode = capn_new_struct(root.seg, 8, 2);
  fnode = capn_new_struct(root.seg, 8, 1);
  gnode = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, hnode.type);
  ASSERT_NE(CAPN_NULL, fnode.type);
  ASSERT_NE(CAPN_NULL, gnode.type);
  capn_write32(root, 0, 1);
  capn_write32(hnode, 0, 2);
  capn_write32(fnode, 0, 3);
  capn_write32(gnode, 0, 4);
  ASSERT_EQ(0, capn_setp(fnode, 0, gnode));
  ASSERT_EQ(0, capn_setp(hnode, 1, fnode));
  ASSERT_EQ(0, capn_setp(root, 0, fnode));
  ASSERT_EQ(0, capn_setp(root, 1, hnode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A union-arm flatten and a plain flatten share a prefix. The two edge
 * kinds stay distinct, and the shared name clashes. */
TEST(JsonAnn, UnionArmAndPlainEdgeClash) {
  struct capn_dyn_field xf, rf[2];
  struct capn_dyn_struct xs, root_s;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&xf, "x", CAPN_DYN_INT32);
  zstruct(&xs, "F", 0, &xf, 1);
  xs.data_words = 1;
  zfield(&rf[0], "p", CAPN_DYN_STRUCT);
  rf[0].json_flatten = 1;
  rf[0].json_prefix = "p";
  rf[0].type.st = &xs;
  zfield(&rf[1], "u", CAPN_DYN_STRUCT);
  rf[1].json_flatten = 1;
  rf[1].json_prefix = "p";
  rf[1].discriminant = 0;
  rf[1].offset = 1;
  rf[1].type.st = &xs;
  zstruct(&root_s, "Root", 2, rf, 2);
  root_s.union_count = 1;

  capn_ptr left, right;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 2);
  left = capn_new_struct(root.seg, 8, 0);
  right = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, left.type);
  ASSERT_NE(CAPN_NULL, right.type);
  capn_write16(root, 0, 0);
  capn_write32(left, 0, 1);
  capn_write32(right, 0, 2);
  ASSERT_EQ(0, capn_setp(root, 0, left));
  ASSERT_EQ(0, capn_setp(root, 1, right));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Annotated names are checked on each struct the encode enters.
 * A group body and a bound parameter count. A null target stays out. */
TEST(JsonAnn, AnnotatedNameCheckFollowsEntry) {
  struct capn_dyn_field clashf[2], rf[2], gf[2], pf;
  struct capn_dyn_struct clash, root_s, group, parent;
  struct capn_dyn_field boxf, holdf;
  struct capn_dyn_struct box, hold;
  struct capn_dyn_type bound;
  struct capn_dyn_scope sc;
  struct capn_dyn_brand br;
  struct capn c;
  capn_ptr root, inner, leaf;
  char *out;

  zfield(&clashf[0], "a", CAPN_DYN_INT32);
  clashf[0].json_name = "k";
  zfield(&clashf[1], "b", CAPN_DYN_INT32);
  clashf[1].json_name = "k";
  clashf[1].offset = 1;
  zstruct(&clash, "Clash", 0, clashf, 2);
  clash.data_words = 1;
  zfield(&rf[0], "n", CAPN_DYN_INT32);
  zfield(&rf[1], "c", CAPN_DYN_STRUCT);
  rf[1].type.st = &clash;
  zstruct(&root_s, "Root", 1, rf, 2);
  root_s.data_words = 1;

  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 7);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"n\":7}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  {
    capn_ptr child = capn_new_struct(root.seg, 8, 0);
    ASSERT_NE(CAPN_NULL, child.type);
    capn_write32(child, 0, 1);
    ASSERT_EQ(0, capn_setp(root, 0, child));
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&gf[0], "a", CAPN_DYN_INT32);
  gf[0].json_name = "k";
  zfield(&gf[1], "b", CAPN_DYN_INT32);
  gf[1].json_name = "k";
  gf[1].offset = 1;
  zstruct(&group, "G", 0, gf, 2);
  group.data_words = 1;
  zfield(&pf, "g", CAPN_DYN_STRUCT);
  pf.is_group = 1;
  pf.type.st = &group;
  zstruct(&parent, "P", 0, &pf, 1);
  parent.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  c.decode_err = 0;
  out = capn_dyn_to_json(&parent, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&parent, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);

  zfield(&boxf, "body", CAPN_DYN_PARAM);
  boxf.type.scope_id = 0x44;
  zstruct(&box, "Box", 1, &boxf, 1);
  box.id = 0x44;
  memset(&bound, 0, sizeof bound);
  bound.kind = CAPN_DYN_STRUCT;
  bound.st = &clash;
  memset(&sc, 0, sizeof sc);
  sc.scope_id = 0x44;
  sc.nparams = 1;
  sc.params = &bound;
  memset(&br, 0, sizeof br);
  br.nscopes = 1;
  br.scopes = &sc;
  zfield(&holdf, "box", CAPN_DYN_STRUCT);
  holdf.type.st = &box;
  holdf.type.brand = &br;
  zstruct(&hold, "Hold", 1, &holdf, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  inner = capn_new_struct(root.seg, 0, 1);
  leaf = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, leaf.type);
  capn_write32(leaf, 0, 4);
  ASSERT_EQ(0, capn_setp(inner, 0, leaf));
  ASSERT_EQ(0, capn_setp(root, 0, inner));
  c.decode_err = 0;
  out = capn_dyn_to_json(&hold, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* C {k, f flatten F{k}} reached from Root {c: C}. Both pointers are set.
 * The two k names meet in C's object. */
TEST(JsonAnn, NestedFlattenNameClash) {
  struct capn c;
  capn_ptr root, cnode, fnode;
  struct capn_dyn_struct root_s, cs, fs;
  struct capn_dyn_field rf, cf[2], ff;
  char *out;

  memset(&root_s, 0, sizeof root_s);
  memset(&cs, 0, sizeof cs);
  memset(&fs, 0, sizeof fs);
  memset(&rf, 0, sizeof rf);
  memset(cf, 0, sizeof cf);
  memset(&ff, 0, sizeof ff);
  zfield(&ff, "k", CAPN_DYN_INT32);
  zstruct(&fs, "F", 0, &ff, 1);
  fs.data_words = 1;
  zfield(&cf[0], "k", CAPN_DYN_INT32);
  zfield(&cf[1], "f", CAPN_DYN_STRUCT);
  cf[1].type.st = &fs;
  cf[1].json_flatten = 1;
  zstruct(&cs, "C", 1, cf, 2);
  cs.data_words = 1;
  zfield(&rf, "c", CAPN_DYN_STRUCT);
  rf.type.st = &cs;
  zstruct(&root_s, "Root", 1, &rf, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cnode = capn_new_struct(root.seg, 8, 1);
  fnode = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, cnode.type);
  ASSERT_NE(CAPN_NULL, fnode.type);
  capn_write32(cnode, 0, 1);
  capn_write32(fnode, 0, 2);
  ASSERT_EQ(0, capn_setp(cnode, 0, fnode));
  ASSERT_EQ(0, capn_setp(root, 0, cnode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* C {k, k, f flatten F} sits under a root that itself flattens C.
 * The local pair fails even when F's pointer is null and json_dup is 0. */
TEST(JsonAnn, NestedLocalClashUnderFlatten) {
  struct capn c;
  capn_ptr root, cnode;
  struct capn_dyn_struct root_s, cs, fs;
  struct capn_dyn_field rf, cf[3], ff;
  char *out;

  memset(&root_s, 0, sizeof root_s);
  memset(&cs, 0, sizeof cs);
  memset(&fs, 0, sizeof fs);
  memset(&rf, 0, sizeof rf);
  memset(cf, 0, sizeof cf);
  memset(&ff, 0, sizeof ff);
  zfield(&ff, "z", CAPN_DYN_INT32);
  zstruct(&fs, "F", 0, &ff, 1);
  fs.data_words = 1;
  zfield(&cf[0], "k", CAPN_DYN_INT32);
  zfield(&cf[1], "k", CAPN_DYN_INT32);
  zfield(&cf[2], "f", CAPN_DYN_STRUCT);
  cf[2].type.st = &fs;
  cf[2].json_flatten = 1;
  zstruct(&cs, "C", 1, cf, 3);
  cs.data_words = 1;
  cf[1].offset = 4;
  zfield(&rf, "c", CAPN_DYN_STRUCT);
  rf.type.st = &cs;
  rf.json_flatten = 1;
  zstruct(&root_s, "Root", 1, &rf, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  cnode = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, cnode.type);
  capn_write32(cnode, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, cnode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* F can cycle through an unset pointer. The message reaches F once,
 * under a flatten edge, and F's two k names still clash. */
TEST(JsonAnn, CycleFirstFlattenNameClash) {
  struct capn c;
  capn_ptr root, fnode;
  struct capn_dyn_struct root_s, fs;
  struct capn_dyn_field rf, ff[3];
  char *out;

  memset(&root_s, 0, sizeof root_s);
  memset(&fs, 0, sizeof fs);
  memset(&rf, 0, sizeof rf);
  memset(ff, 0, sizeof ff);
  zfield(&ff[0], "k", CAPN_DYN_INT32);
  zfield(&ff[1], "k", CAPN_DYN_INT32);
  zfield(&ff[2], "loop", CAPN_DYN_STRUCT);
  ff[2].type.st = &fs;
  zstruct(&fs, "F", 1, ff, 3);
  fs.data_words = 1;
  ff[1].offset = 4;
  zfield(&rf, "f", CAPN_DYN_STRUCT);
  rf.type.st = &fs;
  rf.json_flatten = 1;
  zstruct(&root_s, "Root", 1, &rf, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  fnode = capn_new_struct(root.seg, 8, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, fnode.type);
  capn_write32(fnode, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, fnode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* More than 64 distinct plain structs, each one step from the root.
 * Unique names encode. One struct with two fields named k drops it. */
TEST(JsonAnn, PlainMoreThan64Types) {
  enum { N = 70 };
  struct capn c;
  capn_ptr root, node;
  struct capn_dyn_struct types[N], root_s;
  struct capn_dyn_field fields[N], kids[N], dup[2];
  char tnames[N][8], fnames[N][8], rnames[N][8];
  char *out;
  int i;

  memset(types, 0, sizeof types);
  memset(&root_s, 0, sizeof root_s);
  memset(fields, 0, sizeof fields);
  memset(kids, 0, sizeof kids);
  memset(dup, 0, sizeof dup);
  for (i = 0; i < N; i++) {
    snprintf(tnames[i], sizeof tnames[i], "t%d", i);
    snprintf(fnames[i], sizeof fnames[i], "f%d", i);
    snprintf(rnames[i], sizeof rnames[i], "r%d", i);
    zfield(&fields[i], fnames[i], CAPN_DYN_INT32);
    zstruct(&types[i], tnames[i], 0, &fields[i], 1);
    types[i].data_words = 1;
    zfield(&kids[i], rnames[i], CAPN_DYN_STRUCT);
    kids[i].type.st = &types[i];
    kids[i].offset = (uint32_t) i;
  }
  zstruct(&root_s, "Root", N, kids, N);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, N);
  ASSERT_NE(CAPN_NULL, root.type);
  for (i = 0; i < N; i++) {
    node = capn_new_struct(root.seg, 8, 0);
    ASSERT_NE(CAPN_NULL, node.type);
    capn_write32(node, 0, (uint32_t) (i + 1));
    ASSERT_EQ(0, capn_setp(root, i, node));
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  ASSERT_NE(nullptr, out);
  EXPECT_NE(nullptr, strstr(out, "\"f0\":1"));
  EXPECT_NE(nullptr, strstr(out, "\"f69\":70"));
  free(out);
  capn_free(&c);

  zfield(&dup[0], "k", CAPN_DYN_INT32);
  zfield(&dup[1], "k", CAPN_DYN_INT32);
  dup[1].offset = 4;
  zstruct(&types[N - 1], tnames[N - 1], 0, dup, 2);
  types[N - 1].data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, N);
  ASSERT_NE(CAPN_NULL, root.type);
  for (i = 0; i < N; i++) {
    node = capn_new_struct(root.seg, 8, 0);
    ASSERT_NE(CAPN_NULL, node.type);
    ASSERT_EQ(0, capn_setp(root, i, node));
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Prefix "p" plus child field x, and an empty prefix plus child field px.
 * Both joined names are px. */
TEST(JsonAnn, EmptyPrefixJoinsPx) {
  struct capn c;
  capn_ptr root, anode, bnode;
  struct capn_dyn_struct root_s, as, bs;
  struct capn_dyn_field rf[2], af, bf;
  char *out;

  memset(&root_s, 0, sizeof root_s);
  memset(&as, 0, sizeof as);
  memset(&bs, 0, sizeof bs);
  memset(rf, 0, sizeof rf);
  memset(&af, 0, sizeof af);
  memset(&bf, 0, sizeof bf);
  zfield(&af, "x", CAPN_DYN_INT32);
  zstruct(&as, "A", 0, &af, 1);
  as.data_words = 1;
  zfield(&bf, "px", CAPN_DYN_INT32);
  zstruct(&bs, "B", 0, &bf, 1);
  bs.data_words = 1;
  zfield(&rf[0], "a", CAPN_DYN_STRUCT);
  rf[0].type.st = &as;
  rf[0].json_flatten = 1;
  rf[0].json_prefix = "p";
  zfield(&rf[1], "b", CAPN_DYN_STRUCT);
  rf[1].type.st = &bs;
  rf[1].json_flatten = 1;
  rf[1].offset = 1;
  zstruct(&root_s, "Root", 2, rf, 2);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  anode = capn_new_struct(root.seg, 8, 0);
  bnode = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, anode.type);
  ASSERT_NE(CAPN_NULL, bnode.type);
  capn_write32(anode, 0, 1);
  capn_write32(bnode, 0, 2);
  ASSERT_EQ(0, capn_setp(root, 0, anode));
  ASSERT_EQ(0, capn_setp(root, 1, bnode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, 0);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* X is self-typed. Its loop pointer is unset. Y, the later sibling,
 * repeats a field name. The encode enters Y. */
TEST(JsonAnn, SiblingAfterCycleNameClash) {
  struct capn c;
  capn_ptr root, xnode, ynode;
  struct capn_dyn_struct root_s, xs, ys;
  struct capn_dyn_field rf[2], xf, yf[2];
  char *out;
  int plain;

  memset(&root_s, 0, sizeof root_s);
  memset(&xs, 0, sizeof xs);
  memset(&ys, 0, sizeof ys);
  memset(rf, 0, sizeof rf);
  memset(&xf, 0, sizeof xf);
  memset(yf, 0, sizeof yf);
  zfield(&xf, "loop", CAPN_DYN_STRUCT);
  xf.type.st = &xs;
  zstruct(&xs, "X", 1, &xf, 1);
  zfield(&yf[0], "k", CAPN_DYN_INT32);
  zfield(&yf[1], "k", CAPN_DYN_INT32);
  yf[1].offset = 4;
  zstruct(&ys, "Y", 0, yf, 2);
  ys.data_words = 1;
  zfield(&rf[0], "a", CAPN_DYN_STRUCT);
  rf[0].type.st = &xs;
  zfield(&rf[1], "b", CAPN_DYN_STRUCT);
  rf[1].type.st = &ys;
  rf[1].offset = 1;
  zstruct(&root_s, "Root", 2, rf, 2);
  for (plain = 0; plain < 2; plain++) {
    int flags = CAPN_DYN_COMPACT | (plain ? CAPN_DYN_PLAIN : 0);

    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, 0, 2);
    xnode = capn_new_struct(root.seg, 0, 1);
    ynode = capn_new_struct(root.seg, 8, 0);
    ASSERT_NE(CAPN_NULL, root.type);
    ASSERT_NE(CAPN_NULL, xnode.type);
    ASSERT_NE(CAPN_NULL, ynode.type);
    capn_write32(ynode, 0, 1);
    ASSERT_EQ(0, capn_setp(root, 0, xnode));
    ASSERT_EQ(0, capn_setp(root, 1, ynode));
    c.decode_err = 0;
    out = capn_dyn_to_json(&root_s, root, flags);
    EXPECT_EQ(nullptr, out);
    EXPECT_EQ(1, c.decode_err);
    free(out);
    capn_free(&c);
  }
}

/* The later sibling is a flatten child whose own fields repeat a name.
 * X's loop pointer stays unset, so the walk reaches the child. */
TEST(JsonAnn, FlattenSiblingAfterCycleNameClash) {
  struct capn c;
  capn_ptr root, xnode, ynode;
  struct capn_dyn_struct root_s, xs, ys;
  struct capn_dyn_field rf[2], xf, yf[2];
  char *out;

  memset(&root_s, 0, sizeof root_s);
  memset(&xs, 0, sizeof xs);
  memset(&ys, 0, sizeof ys);
  memset(rf, 0, sizeof rf);
  memset(&xf, 0, sizeof xf);
  memset(yf, 0, sizeof yf);
  zfield(&xf, "loop", CAPN_DYN_STRUCT);
  xf.type.st = &xs;
  zstruct(&xs, "X", 1, &xf, 1);
  zfield(&yf[0], "k", CAPN_DYN_INT32);
  zfield(&yf[1], "k", CAPN_DYN_INT32);
  yf[1].offset = 4;
  zstruct(&ys, "Y", 0, yf, 2);
  ys.data_words = 1;
  zfield(&rf[0], "a", CAPN_DYN_STRUCT);
  rf[0].type.st = &xs;
  zfield(&rf[1], "b", CAPN_DYN_STRUCT);
  rf[1].type.st = &ys;
  rf[1].json_flatten = 1;
  rf[1].offset = 1;
  zstruct(&root_s, "Root", 2, rf, 2);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  xnode = capn_new_struct(root.seg, 0, 1);
  ynode = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, xnode.type);
  ASSERT_NE(CAPN_NULL, ynode.type);
  capn_write32(ynode, 0, 1);
  ASSERT_EQ(0, capn_setp(root, 0, xnode));
  ASSERT_EQ(0, capn_setp(root, 1, ynode));
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, root, CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* 65 distinct names. The name table grows past the old 64-slot bound. */
TEST(JsonAnn, MoreThan64FieldNamesStayInTheDocument) {
  enum { N = 65 };
  struct capn c;
  capn_ptr root;
  struct capn_dyn_struct wide;
  struct capn_dyn_field fields[N];
  char names[N][8];
  char *out;
  int i;
  int flags;

  memset(&wide, 0, sizeof wide);
  memset(fields, 0, sizeof fields);
  for (i = 0; i < N; i++) {
    fname(names[i], i);
    zfield(&fields[i], names[i], CAPN_DYN_INT32);
    fields[i].offset = (uint32_t) i;
  }
  zstruct(&wide, "Wide", 0, fields, N);
  wide.data_words = (uint16_t) ((N + 1) / 2);
  for (flags = 0; flags < 2; flags++) {
    capn_init_malloc(&c);
    root = capn_new_struct(capn_root(&c).seg, wide.data_words * 8, 0);
    ASSERT_NE(CAPN_NULL, root.type);
    capn_write32(root, 0, 1);
    capn_write32(root, (N - 1) * 4, 65);
    c.decode_err = 0;
    out = capn_dyn_to_json(&wide, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    EXPECT_NE(nullptr, strstr(out, "\"f0\":")) << flags;
    EXPECT_NE(nullptr, strstr(out, "\"f64\":")) << flags;
    free(out);
    capn_free(&c);
  }
}

/* 257 joined keys. The key table grows past 256 live keys. */
TEST(JsonAnn, MoreThan256JoinedKeysStayInTheDocument) {
  enum { N = 257 };
  struct capn_dyn_field *fields;
  struct capn_dyn_field zf;
  struct capn_dyn_struct box, z;
  struct capn c;
  capn_ptr root, ch;
  char (*names)[8];
  char *out;
  int i;
  int words = (N * 4 + 7) / 8;

  names = (char (*)[8]) calloc((size_t) N, 8);
  fields = (struct capn_dyn_field *) calloc((size_t) N + 1, sizeof *fields);
  ASSERT_NE(nullptr, names);
  ASSERT_NE(nullptr, fields);
  zfield(&zf, "z", CAPN_DYN_UINT32);
  zstruct(&z, "Z", 0, &zf, 1);
  z.data_words = 1;
  for (i = 0; i < N; i++) {
    fname(names[i], i);
    fields[i].name = names[i];
    fields[i].type.kind = CAPN_DYN_UINT32;
    fields[i].discriminant = CAPN_DYN_NO_DISCRIMINANT;
    fields[i].offset = (uint32_t) i;
  }
  fields[N].name = "child";
  fields[N].type.kind = CAPN_DYN_STRUCT;
  fields[N].type.st = &z;
  fields[N].discriminant = CAPN_DYN_NO_DISCRIMINANT;
  fields[N].json_flatten = 1;
  zstruct(&box, "Many", 1, fields, N + 1);
  box.data_words = (uint16_t) words;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, words * 8, 1);
  ch = capn_new_struct(root.seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  ASSERT_NE(CAPN_NULL, ch.type);
  capn_write32(ch, 0, 7);
  ASSERT_EQ(0, capn_setp(root, 0, ch));
  c.decode_err = 0;
  out = capn_dyn_to_json(&box, root, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_NE(nullptr, strstr(out, "\"f0\":0"));
  EXPECT_NE(nullptr, strstr(out, "\"f256\":0"));
  EXPECT_TRUE(ends_with(out, "\"f256\":0,\"z\":7}"));
  free(out);
  capn_free(&c);
  free(fields);
  free(names);
}

/* A self-typed flatten joins one k from each node. The cycle allows
 * the repeated name, so the chain stays in the document. */
TEST(JsonAnn, LargeFlattenDupChainStaysInTheDocument) {
  enum { N = 32 };
  struct capn_dyn_struct node_s;
  struct capn_dyn_field f[2];
  struct capn c;
  capn_ptr nodes[N];
  char *out;
  int i;
  int flags;

  memset(&node_s, 0, sizeof node_s);
  memset(f, 0, sizeof f);
  zfield(&f[0], "k", CAPN_DYN_INT32);
  zfield(&f[1], "n", CAPN_DYN_STRUCT);
  f[1].json_flatten = 1;
  f[1].offset = 0;
  zstruct(&node_s, "Node", 1, f, 2);
  node_s.data_words = 1;
  f[1].type.st = &node_s;
  capn_init_malloc(&c);
  for (i = 0; i < N; i++) {
    nodes[i] = capn_new_struct(capn_root(&c).seg, 8, 1);
    ASSERT_NE(CAPN_NULL, nodes[i].type);
    capn_write32(nodes[i], 0, (uint32_t) (i + 1));
  }
  for (i = 0; i + 1 < N; i++)
    ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&node_s, nodes[0], flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    EXPECT_NE(nullptr, strstr(out, flags == 0 ? "\"k\":1" : "\"k\": 1")) << flags;
    EXPECT_NE(nullptr, strstr(out, flags == 0 ? "\"k\":32" : "\"k\": 32")) << flags;
    free(out);
  }
  capn_free(&c);
}

/* Two types on each layer, flatten edges to both types on the next
 * layer. Pointer 0 is set. The leaf int stays in the document. */
TEST(JsonAnn, LayeredFlattenDagStaysInTheDocument) {
  enum { L = 4 };
  struct capn_dyn_struct ts[L][2];
  struct capn_dyn_field tf[L][2][2];
  struct capn c;
  capn_ptr node[L][2];
  char *out;
  int layer, side;
  const char *pa = "a";
  const char *pb = "b";

  memset(ts, 0, sizeof ts);
  memset(tf, 0, sizeof tf);
  for (layer = 0; layer < L; layer++) {
    for (side = 0; side < 2; side++) {
      if (layer + 1 == L) {
        if (side == 0) {
          zfield(&tf[layer][side][0], "t", CAPN_DYN_INT32);
          zstruct(&ts[layer][side], "A", 0, tf[layer][side], 1);
          ts[layer][side].data_words = 1;
        } else
          zstruct(&ts[layer][side], "B", 0, NULL, 0);
      } else {
        zfield(&tf[layer][side][0], "a", CAPN_DYN_STRUCT);
        zfield(&tf[layer][side][1], "b", CAPN_DYN_STRUCT);
        tf[layer][side][0].json_flatten = 1;
        tf[layer][side][1].json_flatten = 1;
        tf[layer][side][0].json_prefix = pa;
        tf[layer][side][1].json_prefix = pb;
        tf[layer][side][1].offset = 1;
        zstruct(&ts[layer][side], side ? "B" : "A", 2, tf[layer][side], 2);
      }
    }
  }
  for (layer = 0; layer + 1 < L; layer++) {
    for (side = 0; side < 2; side++) {
      tf[layer][side][0].type.st = &ts[layer + 1][0];
      tf[layer][side][1].type.st = &ts[layer + 1][1];
    }
  }
  capn_init_malloc(&c);
  for (layer = 0; layer < L; layer++) {
    for (side = 0; side < 2; side++) {
      int words = (layer + 1 == L && side == 0) ? 8 : 0;
      int ptrs = (layer + 1 == L) ? 0 : 2;

      node[layer][side] = capn_new_struct(capn_root(&c).seg, words, ptrs);
      ASSERT_NE(CAPN_NULL, node[layer][side].type);
    }
  }
  capn_write32(node[L - 1][0], 0, 1);
  for (layer = 0; layer + 1 < L; layer++)
    ASSERT_EQ(0, capn_setp(node[layer][0], 0, node[layer + 1][0]));
  c.decode_err = 0;
  out = capn_dyn_to_json(&ts[0][0], node[0][0], CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_NE(nullptr, strstr(out, "\"aaat\":1"));
  free(out);
  capn_free(&c);
}

/* Joined root with two live keys. Twelve distinct joined children open
 * and close, each with its own key. The document keeps every key. */
TEST(JsonAnn, JoinedChildrenClose) {
  enum { N = 12 };
  struct capn_dyn_struct root_s, elem_s, leaf_s, kids[N];
  struct capn_dyn_field rf[4], ef[N], kf[N][2];
  struct capn_dyn_type et;
  struct capn c;
  capn_ptr top, list;
  char knames[N][8], anames[N][8];
  char *out;
  int i;

  memset(&et, 0, sizeof et);
  zstruct(&leaf_s, "Leaf", 0, NULL, 0);
  for (i = 0; i < N; i++) {
    snprintf(knames[i], sizeof knames[i], "k%d", i);
    snprintf(anames[i], sizeof anames[i], "a%d", i);
    zfield(&kf[i][0], knames[i], CAPN_DYN_INT32);
    zfield(&kf[i][1], "f", CAPN_DYN_STRUCT);
    kf[i][1].json_flatten = 1;
    kf[i][1].is_group = 1;
    kf[i][1].type.st = &leaf_s;
    zstruct(&kids[i], "Kid", 0, kf[i], 2);
    kids[i].data_words = 1;
    zfield(&ef[i], anames[i], CAPN_DYN_STRUCT);
    ef[i].discriminant = (uint16_t) i;
    ef[i].type.st = &kids[i];
  }
  zstruct(&elem_s, "Elem", 1, ef, N);
  elem_s.data_words = 1;
  elem_s.union_count = N;
  elem_s.union_offset = 0;
  et.kind = CAPN_DYN_STRUCT;
  et.st = &elem_s;
  zfield(&rf[0], "p0", CAPN_DYN_INT32);
  zfield(&rf[1], "p1", CAPN_DYN_INT32);
  rf[1].offset = 1;
  zfield(&rf[2], "j", CAPN_DYN_STRUCT);
  rf[2].json_flatten = 1;
  rf[2].is_group = 1;
  rf[2].type.st = &leaf_s;
  zfield(&rf[3], "xs", CAPN_DYN_LIST);
  rf[3].type.elem = &et;
  zstruct(&root_s, "Root", 1, rf, 4);
  root_s.data_words = 1;
  capn_init_malloc(&c);
  top = capn_new_struct(capn_root(&c).seg, 8, 1);
  list = capn_new_struct_list(capn_root(&c).seg, N, 8, 1);
  ASSERT_NE(CAPN_NULL, top.type);
  ASSERT_NE(CAPN_NULL, list.type);
  capn_write32(top, 0, 1);
  capn_write32(top, 4, 2);
  ASSERT_EQ(0, capn_setp(top, 0, list));
  for (i = 0; i < N; i++) {
    capn_ptr el = capn_getp(list, i, 0);
    capn_ptr ch = capn_new_struct(capn_root(&c).seg, 8, 0);

    ASSERT_NE(CAPN_NULL, el.type);
    ASSERT_NE(CAPN_NULL, ch.type);
    capn_write16(el, 0, (uint16_t) i);
    capn_write32(ch, 0, (uint32_t) (i + 1));
    ASSERT_EQ(0, capn_setp(el, 0, ch));
  }
  c.decode_err = 0;
  out = capn_dyn_to_json(&root_s, top, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_EQ(0, c.decode_err);
  EXPECT_NE(nullptr, strstr(out, "\"p0\":1"));
  EXPECT_NE(nullptr, strstr(out, "\"p1\":2"));
  EXPECT_NE(nullptr, strstr(out, "\"k0\":1"));
  EXPECT_NE(nullptr, strstr(out, "\"k11\":12"));
  free(out);
  capn_free(&c);
}

/* Two types on each of 24 layers. The last layer flattens back to the
 * first, so the walk reaches a type already on the path. Both the
 * long prefix and the root int are omitted. decode_err is 1. */
TEST(JsonAnn, CyclicLayeredFlattenDag) {
  enum { L = 24 };
  struct capn_dyn_struct ts[L][2];
  struct capn_dyn_field tf[L][2][3];
  struct capn c;
  capn_ptr node[L][2];
  char *out;
  int layer, side;
  const char *pa = "a";
  const char *pb = "b";

  memset(ts, 0, sizeof ts);
  memset(tf, 0, sizeof tf);
  for (layer = 0; layer < L; layer++) {
    int next = layer + 1 == L ? 0 : layer + 1;

    for (side = 0; side < 2; side++) {
      zfield(&tf[layer][side][0], "a", CAPN_DYN_STRUCT);
      zfield(&tf[layer][side][1], "b", CAPN_DYN_STRUCT);
      tf[layer][side][0].json_flatten = 1;
      tf[layer][side][1].json_flatten = 1;
      tf[layer][side][0].json_prefix = pa;
      tf[layer][side][1].json_prefix = pb;
      tf[layer][side][1].offset = 1;
      tf[layer][side][0].type.st = &ts[next][0];
      tf[layer][side][1].type.st = &ts[next][1];
      if (side == 0) {
        zfield(&tf[layer][side][2], "t", CAPN_DYN_INT32);
        zstruct(&ts[layer][side], "A", 2, tf[layer][side], 3);
        ts[layer][side].data_words = 1;
      } else {
        zstruct(&ts[layer][side], "B", 2, tf[layer][side], 2);
      }
    }
  }
  capn_init_malloc(&c);
  for (layer = 0; layer < L; layer++) {
    for (side = 0; side < 2; side++) {
      int bytes = side == 0 ? 8 : 0;

      node[layer][side] = capn_new_struct(capn_root(&c).seg, bytes, 2);
      ASSERT_NE(CAPN_NULL, node[layer][side].type);
    }
  }
  capn_write32(node[L - 1][0], 0, 1);
  for (layer = 0; layer + 1 < L; layer++)
    ASSERT_EQ(0, capn_setp(node[layer][0], 0, node[layer + 1][0]));
  c.decode_err = 0;
  out = capn_dyn_to_json(&ts[0][0], node[0][0], CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* Two layers, two types, flatten fields a and b with prefixes a and b.
 * The second layer flattens back to the first. The document is omitted
 * and decode_err is 1. Cap'n Proto 1.4.0 throws on this schema. The
 * oracle row is prefixed-cdag. */
TEST(JsonAnn, PrefixedCdagCycleDropsTheDocument) {
  enum { L = 2 };
  struct capn_dyn_struct ts[L][2];
  struct capn_dyn_field tf[L][2][3];
  struct capn c;
  capn_ptr node[L][2];
  char *out;
  int layer, side;
  const char *pa = "a";
  const char *pb = "b";

  memset(ts, 0, sizeof ts);
  memset(tf, 0, sizeof tf);
  for (layer = 0; layer < L; layer++) {
    int next = layer + 1 == L ? 0 : layer + 1;

    for (side = 0; side < 2; side++) {
      zfield(&tf[layer][side][0], "a", CAPN_DYN_STRUCT);
      zfield(&tf[layer][side][1], "b", CAPN_DYN_STRUCT);
      tf[layer][side][0].json_flatten = 1;
      tf[layer][side][1].json_flatten = 1;
      tf[layer][side][0].json_prefix = pa;
      tf[layer][side][1].json_prefix = pb;
      tf[layer][side][1].offset = 1;
      tf[layer][side][0].type.st = &ts[next][0];
      tf[layer][side][1].type.st = &ts[next][1];
      if (side == 0) {
        zfield(&tf[layer][side][2], "t", CAPN_DYN_INT32);
        zstruct(&ts[layer][side], "A", 2, tf[layer][side], 3);
        ts[layer][side].data_words = 1;
      } else {
        zstruct(&ts[layer][side], "B", 2, tf[layer][side], 2);
      }
    }
  }
  capn_init_malloc(&c);
  for (layer = 0; layer < L; layer++) {
    for (side = 0; side < 2; side++) {
      int bytes = side == 0 ? 8 : 0;

      node[layer][side] = capn_new_struct(capn_root(&c).seg, bytes, 2);
      ASSERT_NE(CAPN_NULL, node[layer][side].type);
    }
  }
  capn_write32(node[L - 1][0], 0, 1);
  ASSERT_EQ(0, capn_setp(node[0][0], 0, node[1][0]));
  c.decode_err = 0;
  out = capn_dyn_to_json(&ts[0][0], node[0][0], CAPN_DYN_COMPACT);
  EXPECT_EQ(nullptr, out);
  EXPECT_EQ(1, c.decode_err);
  free(out);
  capn_free(&c);
}

/* A builder chain v=1, v=2, v=3. Limits 8 and 32 match develop.
 * Limit 8 omits the child. Limit 32 keeps the child and omits the
 * grandchild. Spaced limit 32 returns no document. decode_err is 1.
 * C++ 1.4.0 with traversalLimitInWords 1 throws and writes nothing.
 * That line is trav-chain-limit1 in tests/cpp14-oracle.out. */
TEST(JsonAnn, TraversalBudgetOmitsTheUnreadStruct) {
  struct capn_dyn_field fs[2];
  struct capn_dyn_struct box;
  struct capn c;
  capn_ptr n1, n2, n3;
  const size_t limits[] = {8, 32};
  const char *compact[] = {"{\"v\":1}", "{\"v\":1,\"p\":{\"v\":2}}"};
  const char *spaced[] = {"{\"v\": 1}", NULL};
  const size_t used[] = {0, 32};
  int i, flags;

  zfield(&fs[0], "v", CAPN_DYN_INT32);
  zfield(&fs[1], "p", CAPN_DYN_STRUCT);
  zstruct(&box, "Box", 1, fs, 2);
  box.data_words = 1;
  fs[1].type.st = &box;
  capn_init_malloc(&c);
  n1 = capn_new_struct(capn_root(&c).seg, 8, 1);
  n2 = capn_new_struct(capn_root(&c).seg, 8, 1);
  n3 = capn_new_struct(capn_root(&c).seg, 8, 1);
  ASSERT_NE(CAPN_NULL, n1.type);
  capn_write32(n1, 0, 1);
  capn_write32(n2, 0, 2);
  capn_write32(n3, 0, 3);
  ASSERT_EQ(0, capn_setp(n1, 0, n2));
  ASSERT_EQ(0, capn_setp(n2, 0, n3));
  for (i = 0; i < 2; i++) {
    for (flags = 0; flags < 2; flags++) {
      const char *want = flags == 0 ? compact[i] : spaced[i];
      char *out;

      c.traversal_limit = limits[i];
      c.traversal_used = 0;
      c.decode_err = 0;
      out = capn_dyn_to_json(&box, n1, flags == 0 ? CAPN_DYN_COMPACT : 0);
      if (want == NULL)
        EXPECT_EQ(nullptr, out) << limits[i] << " " << flags;
      else {
        ASSERT_NE(nullptr, out) << limits[i] << " " << flags;
        EXPECT_STREQ(want, out) << limits[i] << " " << flags;
      }
      EXPECT_EQ(1, c.decode_err) << limits[i] << " " << flags;
      EXPECT_EQ(used[i], c.traversal_used) << limits[i] << " " << flags;
      free(out);
    }
  }
  capn_free(&c);
}

/* A near list word past the segment, element type left null.
 * Develop prints {} and decode_err is 1.
 * A typed UInt32 element is list-past-u32 in tests/cpp14-oracle.out.
 * 1.4.0 throws on that word, so the encoder returns no document and
 * decode_err is 1. */
TEST(JsonAnn, NullElementPastTheSegmentMatchesDevelop) {
  struct capn_dyn_field f;
  struct capn_dyn_struct box;
  struct capn_dyn_type u32;
  struct capn c;
  capn_ptr root;
  char *out;
  int flags;
  const uint64_t word = 1ull | (100ull << 2) | (7ull << 32) | (1ull << 35);

  zfield(&f, "xs", CAPN_DYN_LIST);
  zstruct(&box, "Box", 1, &f, 1);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 1);
  ASSERT_NE(CAPN_NULL, root.type);
  put_le64(root.data, word);
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_STREQ("{}", out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  memset(&u32, 0, sizeof u32);
  u32.kind = CAPN_DYN_UINT32;
  f.type.elem = &u32;
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&box, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* One field whose name equals the discriminator string.
 * The clash is reported before a second field name exists. */
TEST(JsonAnn, OneFieldDiscNameMatchesTheField) {
  struct capn_dyn_field f;
  struct capn_dyn_struct s;
  struct capn c;
  capn_ptr root;
  char *out;
  int flags;

  zfield(&f, "k", CAPN_DYN_INT32);
  f.discriminant = 0;
  zstruct(&s, "One", 0, &f, 1);
  s.data_words = 1;
  s.union_count = 1;
  s.json_has_disc = 1;
  s.json_disc_name = "k";
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write16(root, 0, 0);
  capn_write32(root, 4, 3);
  for (flags = 0; flags < 2; flags++) {
    c.decode_err = 0;
    out = capn_dyn_to_json(&s, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
  }
  capn_free(&c);
}

/* The first field name does not allocate the name table.
 * A second field name does. */
TEST(JsonAnn, FirstFieldNameDoesNotAllocateTheTable) {
  struct capn_dyn_field one_f, two_f[2];
  struct capn_dyn_struct one, two;
  struct capn c;
  capn_ptr root;
  char *out;

  zfield(&one_f, "k", CAPN_DYN_INT32);
  zstruct(&one, "One", 0, &one_f, 1);
  one.data_words = 1;
  zfield(&two_f[0], "k", CAPN_DYN_INT32);
  zfield(&two_f[1], "m", CAPN_DYN_INT32);
  two_f[1].offset = 1;
  zstruct(&two, "Two", 0, two_f, 2);
  two.data_words = 1;
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 8, 0);
  ASSERT_NE(CAPN_NULL, root.type);
  capn_write32(root, 0, 1);
  capn_write32(root, 4, 2);
#if NAME_TAB_COUNT
  name_tab_hits = 0;
  name_tab_watch = 1;
#endif
  out = capn_dyn_to_json(&one, root, 0);
#if NAME_TAB_COUNT
  name_tab_watch = 0;
#endif
  ASSERT_NE(nullptr, out);
#if NAME_TAB_COUNT
  EXPECT_EQ(0, name_tab_hits);
#endif
  free(out);
#if NAME_TAB_COUNT
  name_tab_hits = 0;
  name_tab_watch = 1;
#endif
  out = capn_dyn_to_json(&two, root, 0);
#if NAME_TAB_COUNT
  name_tab_watch = 0;
#endif
  ASSERT_NE(nullptr, out);
#if NAME_TAB_COUNT
  EXPECT_GT(name_tab_hits, 0);
#endif
  free(out);
  capn_free(&c);
}

/* Two sibling objects each join through an empty group. Each object
 * inserts one key set and releases it on the way out. Compact and
 * spaced both write "ac" in the second object. These keys still
 * resolve when a delete clears the slot and leaves the later probes
 * in place. Skipping the release drops both documents. */
TEST(JsonAnn, ReleasedJoinKeysStayReachable) {
  static const char *first[] = {"da", "db", "ac", "cc", "bb", "bd",
                                "cb", "ca", "bc", "ad", "ba", "ab"};
  static const char *second[] = {"cc", "bc", "db", "cb", "ab", "bb",
                                 "ad", "ac", "ca", "da", "bd", "ba"};
  struct capn_dyn_field fa[13], fb[13], rootf[2];
  struct capn_dyn_struct leaf, ca, cb, root_s;
  struct capn c;
  capn_ptr root, a, b;
  char *out;
  int i;

  zstruct(&leaf, "Leaf", 0, NULL, 0);
  for (i = 0; i < 12; i++) {
    zfield(&fa[i], first[i], CAPN_DYN_INT32);
    fa[i].offset = (uint32_t)i;
    zfield(&fb[i], second[i], CAPN_DYN_INT32);
    fb[i].offset = (uint32_t)i;
  }
  zfield(&fa[12], "j", CAPN_DYN_STRUCT);
  fa[12].is_group = 1;
  fa[12].json_flatten = 1;
  fa[12].type.st = &leaf;
  zfield(&fb[12], "j", CAPN_DYN_STRUCT);
  fb[12].is_group = 1;
  fb[12].json_flatten = 1;
  fb[12].type.st = &leaf;
  zstruct(&ca, "A", 0, fa, 13);
  ca.data_words = 6;
  zstruct(&cb, "B", 0, fb, 13);
  cb.data_words = 6;
  zfield(&rootf[0], "left", CAPN_DYN_STRUCT);
  rootf[0].type.st = &ca;
  zfield(&rootf[1], "right", CAPN_DYN_STRUCT);
  rootf[1].offset = 1;
  rootf[1].type.st = &cb;
  zstruct(&root_s, "Root", 2, rootf, 2);
  capn_init_malloc(&c);
  root = capn_new_struct(capn_root(&c).seg, 0, 2);
  a = capn_new_struct(root.seg, 48, 0);
  b = capn_new_struct(root.seg, 48, 0);
  ASSERT_NE(CAPN_NULL, a.type);
  ASSERT_EQ(0, capn_setp(root, 0, a));
  ASSERT_EQ(0, capn_setp(root, 1, b));
  for (int flags = 0; flags < 2; flags++) {
    const char *needle = flags == 0 ? "\"ac\":0" : "\"ac\": 0";

    c.decode_err = 0;
    out = capn_dyn_to_json(&root_s, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
    ASSERT_NE(nullptr, out) << flags;
    EXPECT_EQ(0, c.decode_err) << flags;
    EXPECT_NE(nullptr, strstr(out, needle)) << flags;
    free(out);
  }
  capn_free(&c);
}

/* The lifted follow must not link a lookup segment into the message.
 * A double-far pad names segment 2. segnum is 3, so that id is in
 * range and absent. traversal_limit 8 is below the pad's 16-byte
 * charge, so the budgeted read never asks for segment 2.
 * An empty target and a live target both keep {"k":7}.
 * After the lookup is cleared, capn_getp does not return the struct. */
static int s49_lookups;
static struct capn_segment *s49_target;

static struct capn_segment *s49_lookup(void *user, uint32_t id) {
  int *n = (int *) user;

  *n += 1;
  if (id == 2)
    return s49_target;
  return NULL;
}

static int s49_segcount(struct capn *c) {
  struct capn_segment *s;
  int n = 0;

  for (s = c->seglist; s != NULL; s = s->next)
    n++;
  return n;
}

TEST(JsonAnn, LiftedFarReadDoesNotLinkTheLookupSegment) {
  struct capn_dyn_field kf, inner, xf;
  struct capn_dyn_field holdf[2];
  struct capn_dyn_struct leaf, hold;
  int live;

  zfield(&xf, "x", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &xf, 1);
  leaf.data_words = 1;
  zfield(&kf, "k", CAPN_DYN_INT32);
  zfield(&inner, "inner", CAPN_DYN_STRUCT);
  inner.type.st = &leaf;
  holdf[0] = kf;
  holdf[1] = inner;
  zstruct(&hold, "Hold", 1, holdf, 2);
  hold.data_words = 1;
  for (live = 0; live < 2; live++) {
    int flags;

    for (flags = 0; flags < 2; flags++) {
      struct capn c;
      struct capn_segment *pad;
      struct capn_segment target;
      char body[8];
      capn_ptr root, got;
      char *out;
      int before;
      const char *want = flags == 0 ? "{\"k\":7}" : "{\"k\": 7}";

      memset(&target, 0, sizeof target);
      memset(body, 0, sizeof body);
      body[0] = 9;
      target.data = body;
      target.cap = 8;
      target.len = live ? 8 : 0;
      s49_target = &target;
      s49_lookups = 0;
      capn_init_malloc(&c);
      c.lookup = s49_lookup;
      c.user = &s49_lookups;
      root = capn_new_struct(capn_root(&c).seg, 8, 1);
      ASSERT_NE(CAPN_NULL, root.type) << live << flags;
      capn_write32(root, 0, 7);
      pad = kind_room(&c, 16);
      ASSERT_NE(nullptr, pad) << live << flags;
      pad->len = 16;
      put_le64(pad->data, 2ull | (2ull << 32));
      put_le64(pad->data + 8, 1ull << 32);
      put_le64(root.data + root.datasz, 6ull | (1ull << 32));
      c.segnum = 3;
      c.traversal_limit = 8;
      c.traversal_used = 0;
      c.decode_err = 0;
      before = s49_segcount(&c);
      out = capn_dyn_to_json(&hold, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
      EXPECT_NE(nullptr, out) << live << flags;
      EXPECT_STREQ(want, out) << live << flags;
      EXPECT_EQ(1, c.decode_err) << live << flags;
      EXPECT_EQ(0, s49_lookups) << live << flags;
      EXPECT_EQ(before, s49_segcount(&c)) << live << flags;
      EXPECT_EQ(8u, c.traversal_limit) << live << flags;
      c.lookup = NULL;
      c.traversal_limit = 1024;
      c.traversal_used = 0;
      c.decode_err = 0;
      got = capn_getp(root, 0, 1);
      EXPECT_EQ(CAPN_NULL, got.type) << live << flags;
      EXPECT_EQ(1, c.decode_err) << live << flags;
      free(out);
      capn_free(&c);
    }
  }
}

/* Each object is one-digit k, a nested child, and an empty flattened
 * group, so the object joins and the name k stays in the table.
 * The child is emitted before k. Compact length is 7 + 16*(n-1):
 * 64 is 1015, 256 is 4087, 257 is 4103, 400 is 6391.
 * A generation narrower than the nesting limit clashes at 257. */
static std::string joined_same_name(int n) {
  std::string s = "{\"k\":1}";
  int i;

  for (i = 1; i < n; i++)
    s = "{\"child\":" + s + ",\"k\":1}";
  return s;
}

static int count_key(const char *doc, const char *key) {
  int n = 0;
  const char *p = doc;

  if (p == NULL)
    return 0;
  while ((p = strstr(p, key)) != NULL) {
    n++;
    p++;
  }
  return n;
}

TEST(JsonAnn, JoinedSameNamePast256StaysInTheDocument) {
  struct capn_dyn_field f[3];
  struct capn_dyn_struct node, leaf;
  struct Row {
    int depth;
    int nest;
    int compact;
  };
  Row rows[4] = {
      {64, 0, 1015},
      {256, 400, 4087},
      {257, 400, 4103},
      {400, 400, 6391},
  };
  int row;

  zfield(&f[0], "child", CAPN_DYN_STRUCT);
  zfield(&f[1], "k", CAPN_DYN_INT32);
  zfield(&f[2], "g", CAPN_DYN_STRUCT);
  zstruct(&leaf, "Leaf", 0, NULL, 0);
  zstruct(&node, "Node", 1, f, 3);
  node.data_words = 1;
  f[0].type.st = &node;
  f[2].is_group = 1;
  f[2].json_flatten = 1;
  f[2].type.st = &leaf;
  for (row = 0; row < 4; row++) {
    int flags;

    for (flags = 0; flags < 2; flags++) {
      struct capn c;
      capn_ptr *nodes;
      capn_ptr root;
      char *out;
      int depth = rows[row].depth;
      int i;
      std::string want;

      if (flags == 0) {
        want = joined_same_name(depth);
        ASSERT_EQ(rows[row].compact, (int) want.size()) << depth;
      }
      nodes = (capn_ptr *) calloc((size_t) depth, sizeof *nodes);
      ASSERT_NE(nullptr, nodes) << depth;
      capn_init_malloc(&c);
      if (rows[row].nest > 0)
        c.nesting_limit = rows[row].nest;
      root.seg = capn_root(&c).seg;
      for (i = depth - 1; i >= 0; i--) {
        nodes[i] = capn_new_struct(root.seg, 8, 1);
        ASSERT_NE(CAPN_NULL, nodes[i].type) << depth << i;
        capn_write32(nodes[i], 0, 1);
        if (i + 1 < depth) {
          ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1])) << depth << i;
        }
      }
      c.decode_err = 0;
      out = capn_dyn_to_json(&node, nodes[0], flags == 0 ? CAPN_DYN_COMPACT : 0);
      ASSERT_NE(nullptr, out) << depth << flags;
      EXPECT_EQ(0, c.decode_err) << depth << flags;
      if (flags == 0)
        EXPECT_EQ(want, std::string(out)) << depth;
      else {
        EXPECT_EQ(depth, count_key(out, "\"k\":")) << depth;
        EXPECT_NE(nullptr, strstr(out, "{\"k\": 1}")) << depth;
      }
      free(out);
      capn_free(&c);
      free(nodes);
    }
  }
}

/* Two structs, each an is_group $Json.flatten field of the other.
 * 1.4.0 throws "cyclic JSON flattening detected" on that schema.
 * The encode gives no document and decode_err is 1, including when
 * a scalar sits before the group. */
TEST(JsonAnn, GroupFlattenCycleReturnsNoDocument) {
  struct capn_dyn_field fa, fb;
  struct capn_dyn_struct a, b;
  int scalar;

  for (scalar = 0; scalar < 2; scalar++) {
    struct capn_dyn_field af[2];
    int flags;

    zfield(&fb, "a", CAPN_DYN_STRUCT);
    zstruct(&b, "B", 0, &fb, 1);
    if (scalar) {
      zfield(&af[0], "k", CAPN_DYN_INT32);
      zfield(&af[1], "b", CAPN_DYN_STRUCT);
      zstruct(&a, "A", 0, af, 2);
      a.data_words = 1;
      af[1].is_group = 1;
      af[1].json_flatten = 1;
      af[1].type.st = &b;
    } else {
      zfield(&fa, "b", CAPN_DYN_STRUCT);
      zstruct(&a, "A", 0, &fa, 1);
      fa.is_group = 1;
      fa.json_flatten = 1;
      fa.type.st = &b;
    }
    fb.is_group = 1;
    fb.json_flatten = 1;
    fb.type.st = &a;
    for (flags = 0; flags < 2; flags++) {
      struct capn c;
      capn_ptr root;
      char *out;

      capn_init_malloc(&c);
      root = capn_new_struct(capn_root(&c).seg, scalar ? 8 : 0, 0);
      ASSERT_NE(CAPN_NULL, root.type) << scalar << flags;
      if (scalar)
        capn_write32(root, 0, 1);
      c.decode_err = 0;
      out = capn_dyn_to_json(&a, root, flags == 0 ? CAPN_DYN_COMPACT : 0);
      EXPECT_EQ(nullptr, out) << scalar << flags;
      EXPECT_EQ(1, c.decode_err) << scalar << flags;
      free(out);
      capn_free(&c);
    }
  }
}

/* The ancestor walk follows the session nesting limit.
 * A chain of 80 with nesting_limit 200 writes the leaf.
 * The default limit of 64 does not. */
TEST(JsonAnn, AncestorWalkFollowsTheSessionNestingLimit) {
  struct capn_dyn_field f[2];
  struct capn_dyn_struct node;
  int nest;

  zfield(&f[0], "v", CAPN_DYN_INT32);
  zfield(&f[1], "p", CAPN_DYN_STRUCT);
  zstruct(&node, "Node", 1, f, 2);
  node.data_words = 1;
  f[1].type.st = &node;
  for (nest = 0; nest < 2; nest++) {
    int flags;

    for (flags = 0; flags < 2; flags++) {
      struct capn c;
      capn_ptr nodes[80];
      char *out;
      int i;
      const char *leaf = flags == 0 ? "\"v\":80" : "\"v\": 80";

      capn_init_malloc(&c);
      if (nest)
        c.nesting_limit = 200;
      for (i = 79; i >= 0; i--) {
        nodes[i] = capn_new_struct(capn_root(&c).seg, 8, 1);
        ASSERT_NE(CAPN_NULL, nodes[i].type);
        capn_write32(nodes[i], 0, (uint32_t) (i + 1));
        if (i + 1 < 80) {
          ASSERT_EQ(0, capn_setp(nodes[i], 0, nodes[i + 1]));
        }
      }
      c.decode_err = 0;
      out = capn_dyn_to_json(&node, nodes[0], flags == 0 ? CAPN_DYN_COMPACT : 0);
      ASSERT_NE(nullptr, out) << nest << flags;
      /* Past the session limit the closed prefix stays and decode_err is 1.
       * nesting_limit 200 writes the leaf and leaves decode_err 0. */
      if (nest) {
        EXPECT_EQ(0, c.decode_err) << flags;
        EXPECT_NE(nullptr, strstr(out, leaf)) << flags;
      } else {
        EXPECT_EQ(1, c.decode_err) << flags;
        EXPECT_EQ(nullptr, strstr(out, leaf)) << flags;
      }
      free(out);
      capn_free(&c);
    }
  }
}

/* Pretty mode fills a flattened pointer through json_fill_fields.
 * That walk checks capn_json_cycle and does not push the child.
 * Root flattens to A, A flattens to B, and B flattens back to A.
 * The cycle is not a self-pointer. Both forms return no document
 * and decode_err is 1. The nesting limit is far above the walk,
 * so a missed cycle cannot look like the nesting stop. */
TEST(JsonAnn, PrettyFlattenHopCycleReturnsNoDocument) {
  struct capn_dyn_field fr, fa, fb;
  struct capn_dyn_struct R, A, B;
  int flags;

  zfield(&fr, "a", CAPN_DYN_STRUCT);
  zfield(&fa, "b", CAPN_DYN_STRUCT);
  zfield(&fb, "a", CAPN_DYN_STRUCT);
  zstruct(&R, "R", 1, &fr, 1);
  zstruct(&A, "A", 1, &fa, 1);
  zstruct(&B, "B", 1, &fb, 1);
  fr.json_flatten = 1;
  fr.type.st = &A;
  fa.json_flatten = 1;
  fa.type.st = &B;
  fb.json_flatten = 1;
  fb.type.st = &A;
  for (flags = 0; flags < 2; flags++) {
    struct capn c;
    capn_ptr r, a, b;
    char *out;

    capn_init_malloc(&c);
    c.nesting_limit = 100000;
    r = capn_new_struct(capn_root(&c).seg, 0, 1);
    a = capn_new_struct(r.seg, 0, 1);
    b = capn_new_struct(r.seg, 0, 1);
    ASSERT_NE(CAPN_NULL, r.type);
    ASSERT_EQ(0, capn_setp(r, 0, a));
    ASSERT_EQ(0, capn_setp(a, 0, b));
    ASSERT_EQ(0, capn_setp(b, 0, a));
    c.decode_err = 0;
    out = capn_dyn_to_json(&R, r, flags == 0 ? CAPN_DYN_COMPACT : 0);
    EXPECT_EQ(nullptr, out) << flags;
    EXPECT_EQ(1, c.decode_err) << flags;
    free(out);
    capn_free(&c);
  }
}

/* Root writes key a, then Mid flattens a null leaf.
 * Mid's frame base equals the live key count.
 * key_leave releases that frame.
 * Compact and pretty both keep the document and decode_err stays 0. */
TEST(JsonAnn, JoinFrameAtTheLiveCountStaysADocument) {
  struct capn_dyn_field leafk, midf, rootf[2];
  struct capn_dyn_struct leaf, mid, root;
  struct capn c;
  capn_ptr r, m;
  char *out;

  zfield(&leafk, "k", CAPN_DYN_UINT32);
  zstruct(&leaf, "Leaf", 0, &leafk, 1);
  leaf.data_words = 1;
  zfield(&midf, "leaf", CAPN_DYN_STRUCT);
  midf.type.st = &leaf;
  midf.json_flatten = 1;
  zstruct(&mid, "Mid", 1, &midf, 1);
  zfield(&rootf[0], "a", CAPN_DYN_UINT32);
  zfield(&rootf[1], "mid", CAPN_DYN_STRUCT);
  rootf[1].type.st = &mid;
  rootf[1].json_flatten = 1;
  zstruct(&root, "Root", 1, rootf, 2);
  root.data_words = 1;

  capn_init_malloc(&c);
  r = capn_new_struct(capn_root(&c).seg, 8, 1);
  m = capn_new_struct(r.seg, 0, 1);
  capn_write32(r, 0, 7);
  ASSERT_EQ(0, capn_setp(r, 0, m));

  c.decode_err = 0;
  out = capn_dyn_to_json(&root, r, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"a\":7}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);

  c.decode_err = 0;
  out = capn_dyn_to_json(&root, r, 0);
  ASSERT_NE(nullptr, out);
  EXPECT_STREQ("{\"a\": 7}", out);
  EXPECT_EQ(0, c.decode_err);
  free(out);
  capn_free(&c);
}
