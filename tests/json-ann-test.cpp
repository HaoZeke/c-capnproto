/* json-ann-test.cpp
 *
 * $Json.name, flatten, discriminator, base64 and hex on the dynamic
 * codec. The compact JSON is what JsonCodec emits for the same schema.
 */

#include <gtest/gtest.h>
#include <climits>
#include <cstddef>
#include <cstring>
#include <string>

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
  memset(&err, 0, sizeof err);
  capn_init_malloc(&c);
  st = capn_new_struct(capn_root(&c).seg, CycleA_dyn.data_words * 8, CycleA_dyn.pointers);
  ASSERT_NE(CAPN_NULL, st.type);
  out = capn_dyn_to_json(&CycleA_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, out) << "encode";
  free(out);
  out = capn_dyn_to_json(&CycleA_dyn, st, 0);
  ASSERT_NE(nullptr, out) << "pretty";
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

/* A flattened child in a flatten cycle, or one that reaches such a
 * cycle, adds none of its keys. These keep the base output. */
TEST(JsonAnn, KeysBehindAFlattenCycleKeepBase) {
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
    out = capn_dyn_to_json(r.s, st, CAPN_DYN_COMPACT);
    ASSERT_NE(nullptr, out) << r.s->name;
    EXPECT_STREQ("{\"k\":1,\"k\":2}", out);
    free(out);
    out = capn_dyn_to_json(r.s, st, 0);
    ASSERT_NE(nullptr, out) << r.s->name;
    EXPECT_STREQ("{\"k\": 1, \"k\": 2}", out);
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
