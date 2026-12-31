/* Checks JSON encode and decode against Cap'n Proto 1.6.1 compat/json.c++. */

#include <gtest/gtest.h>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

#include <ftw.h>
#include <sys/stat.h>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif
#if defined(_POSIX_THREADS) && _POSIX_THREADS > 0
#include <pthread.h>
#define JSON_TEST_THREADS 1
#endif

extern "C" {
#include "capn-dyn.h"
#include "capnp_c.h"
#include "jsonann.capnp.h"
#include "reflect.capnp.h"
}

namespace {

struct capn_dyn_error err;

void clear_err() { memset(&err, 0, sizeof err); }

int decode(const struct capn_dyn_struct *s, const char *json, struct capn *c, capn_ptr *st) {
  clear_err();
  capn_init_malloc(c);
  return capn_dyn_from_json(s, json, strlen(json), capn_root(c).seg, st, &err);
}

std::string canonical(struct capn *c) {
  struct capn d;
  std::string out;
  capn_init_malloc(&d);
  if (capn_canonicalize(c, &d) == 0 && d.seglist != NULL)
    out.assign(d.seglist->data, d.seglist->len);
  capn_free(&d);
  return out;
}

std::string hex_of(const std::string &b) {
  static const char *digits = "0123456789abcdef";
  std::string h;
  h.resize(b.size() * 2);
  for (size_t i = 0; i < b.size(); i++) {
    unsigned char c = (unsigned char) b[i];
    h[i * 2] = digits[c >> 4];
    h[i * 2 + 1] = digits[c & 15];
  }
  return h;
}

const struct capn_dyn_field *need(const struct capn_dyn_struct *s, const char *name) {
  const struct capn_dyn_field *f = capn_dyn_find_field(s, name);
  EXPECT_NE(nullptr, f) << name;
  return f;
}

}  // namespace

TEST(JsonParity, UnquotedInt64AndUint64MaxStayOutOfRange) {
  struct capn c;
  capn_ptr st;
  const struct capn_dyn_field *i64 = need(&Defaults_dyn, "i64");
  const struct capn_dyn_field *u64 = need(&Defaults_dyn, "u64");

  ASSERT_NE(0, decode(&Defaults_dyn, "{\"i64\":9223372036854775807}", &c, &st));
  capn_free(&c);
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"u64\":18446744073709551615}", &c, &st));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"i64\":9223372036854774784}", &c, &st)) << err.message;
  EXPECT_EQ(9223372036854774784ll, capn_dyn_bits_to_i64(i64, capn_dyn_get_bits(st, i64)));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"u64\":18446744073709549568}", &c, &st)) << err.message;
  EXPECT_EQ(18446744073709549568ull, capn_dyn_get_bits(st, u64));
  capn_free(&c);
}

TEST(JsonParity, NumbersRoundThroughDouble) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"i64\": 9007199254740993}", &c, &st)) << err.message;
  const struct capn_dyn_field *i64 = need(&Defaults_dyn, "i64");
  EXPECT_EQ(9007199254740992ll, capn_dyn_bits_to_i64(i64, capn_dyn_get_bits(st, i64)));
  capn_free(&c);

  ASSERT_NE(0, decode(&Defaults_dyn, "{\"u64\": 18446744073709551615}", &c, &st));
  EXPECT_NE('\0', err.message[0]);
  capn_free(&c);
}

TEST(JsonParity, QuotedIntegersStayExact) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"i64\":\"-9223372036854775808\"}", &c, &st)) << err.message;
  const struct capn_dyn_field *i64 = need(&Defaults_dyn, "i64");
  EXPECT_EQ(INT64_MIN, capn_dyn_bits_to_i64(i64, capn_dyn_get_bits(st, i64)));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"u64\":\"18446744073709551615\"}", &c, &st)) << err.message;
  const struct capn_dyn_field *u64 = need(&Defaults_dyn, "u64");
  EXPECT_EQ(~0ull, capn_dyn_get_bits(st, u64));
  capn_free(&c);
}

TEST(JsonParity, NullRejectedForTextDataAndList) {
  struct capn c;
  capn_ptr st;
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"t\": null}", &c, &st));
  capn_free(&c);
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"d\": null}", &c, &st));
  capn_free(&c);
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"lst\": null}", &c, &st));
  capn_free(&c);
}

TEST(JsonParity, NullOnVoidAndIntegerStay) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"v\": null}", &c, &st)) << err.message;
  capn_free(&c);
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"i8\": null}", &c, &st));
  capn_free(&c);
}

TEST(JsonParity, UnannotatedDataRejectsAString) {
  struct capn c;
  capn_ptr st;
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"d\": \"ab\"}", &c, &st));
  capn_free(&c);
}

TEST(JsonParity, DataArrayBase64AndHexStay) {
  struct capn c;
  capn_ptr st;
  capn_list8 bytes;
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"d\": [1, 2]}", &c, &st)) << err.message;
  bytes.p = capn_dyn_get_ptr(st, need(&Defaults_dyn, "d"));
  ASSERT_EQ(2, capn_len(bytes));
  EXPECT_EQ(1, capn_get8(bytes, 0));
  EXPECT_EQ(2, capn_get8(bytes, 1));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"b64\":\"YWI=\",\"hx\":\"61\",\"hue\":\"verde\"}", &c, &st))
      << err.message;
  bytes.p = capn_dyn_get_ptr(st, need(&Doc_dyn, "b64"));
  ASSERT_EQ(2, capn_len(bytes));
  EXPECT_EQ('a', capn_get8(bytes, 0));
  EXPECT_EQ('b', capn_get8(bytes, 1));
  bytes.p = capn_dyn_get_ptr(st, need(&Doc_dyn, "hx"));
  ASSERT_EQ(1, capn_len(bytes));
  EXPECT_EQ('a', capn_get8(bytes, 0));
  EXPECT_EQ(1u, capn_dyn_get_bits(st, need(&Doc_dyn, "hue")));
  capn_free(&c);
}

TEST(JsonParity, UnknownFieldsAreIgnored) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"nope\": 1}", &c, &st)) << err.message;
  capn_free(&c);
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"i8\": 3, \"nope\": 1}", &c, &st)) << err.message;
  EXPECT_EQ(3, capn_dyn_bits_to_i64(need(&Defaults_dyn, "i8"),
                                   capn_dyn_get_bits(st, need(&Defaults_dyn, "i8"))));
  capn_free(&c);
}

TEST(JsonParity, TextUnknownFieldStaysRejected) {
  struct capn c;
  capn_ptr st;
  clear_err();
  capn_init_malloc(&c);
  EXPECT_NE(0, capn_dyn_from_text(&Defaults_dyn, "(nope = 1)", strlen("(nope = 1)"),
                                 capn_root(&c).seg, &st, &err));
  capn_free(&c);
}

TEST(JsonParity, NegativeLeadingZeroMatchesCpp) {
  struct capn c;
  capn_ptr st;
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"i8\":-010}", &c, &st));
  capn_free(&c);
}

TEST(JsonParity, StructNullIsRejected) {
  struct capn c;
  capn_ptr st;
  ASSERT_NE(0, decode(&Nested_dyn, "{\"i\":null}", &c, &st));
  capn_free(&c);
}

TEST(JsonParity, NestedPrettyJsonMatchesCpp) {
  struct capn c;
  capn_ptr st;
  const char *text =
      "(label = \"root\", n = 1, kids = ["
      "(label = \"abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUV\", n = 2),"
      "(label = \"beta\", n = 3, kids = ["
      "(label = \"gamma\", n = 4),"
      "(label = \"delta\", n = 5)])])";
  const char *pretty =
      "{ \"label\": \"root\",\n"
      "  \"kids\": [\n"
      "    { \"label\": \"abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUV\",\n"
      "      \"n\": 2 },\n"
      "    { \"label\": \"beta\",\n"
      "      \"kids\": [{\"label\": \"gamma\", \"n\": 4}, {\"label\": \"delta\", \"n\": 5}],\n"
      "      \"n\": 3 } ],\n"
      "  \"n\": 1 }";
  clear_err();
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_text(&Node_dyn, text, strlen(text), capn_root(&c).seg, &st, &err))
      << err.message;
  char *wide = capn_dyn_to_json(&Node_dyn, st, 0);
  ASSERT_NE(nullptr, wide);
  EXPECT_EQ(pretty, std::string(wide));
  free(wide);
  capn_free(&c);
}

TEST(JsonParity, LeadingZeroInAJsonNumberIsRejected) {
  struct capn c;
  capn_ptr st;
  ASSERT_NE(0, decode(&Defaults_dyn, "{\"i8\": 010}", &c, &st));
  capn_free(&c);
}

TEST(JsonParity, ZeroPointFiveAndNegativeZeroStay) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"i8\": 0}", &c, &st)) << err.message;
  EXPECT_EQ(0, capn_dyn_bits_to_i64(need(&Defaults_dyn, "i8"),
                                   capn_dyn_get_bits(st, need(&Defaults_dyn, "i8"))));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"f64\": 0.5}", &c, &st)) << err.message;
  EXPECT_DOUBLE_EQ(0.5, capn_dyn_bits_to_f64(need(&Defaults_dyn, "f64"),
                                            capn_dyn_get_bits(st, need(&Defaults_dyn, "f64"))));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"f64\": -0}", &c, &st)) << err.message;
  {
    double z = capn_dyn_bits_to_f64(need(&Defaults_dyn, "f64"),
                                   capn_dyn_get_bits(st, need(&Defaults_dyn, "f64")));
    EXPECT_TRUE(z == 0.0);
    EXPECT_TRUE(std::signbit(z));
  }
  capn_free(&c);

  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"i8\": -0}", &c, &st)) << err.message;
  EXPECT_EQ(0, capn_dyn_bits_to_i64(need(&Defaults_dyn, "i8"),
                                   capn_dyn_get_bits(st, need(&Defaults_dyn, "i8"))));
  capn_free(&c);
}

TEST(JsonParity, TextLeadingZeroIsOctal) {
  struct capn c;
  capn_ptr st;
  clear_err();
  capn_init_malloc(&c);
  EXPECT_EQ(0, capn_dyn_from_text(&Defaults_dyn, "(i8 = 010)", strlen("(i8 = 010)"),
                                 capn_root(&c).seg, &st, &err))
      << err.message;
  EXPECT_EQ(8, capn_dyn_bits_to_i64(need(&Defaults_dyn, "i8"),
                                   capn_dyn_get_bits(st, need(&Defaults_dyn, "i8"))));
  capn_free(&c);
}

TEST(JsonParity, SurrogatePairMatchesCppBytes) {
  const char *json =
      "{\"t\": \"\\u00e9\\ud83d\\ude00\\n\", \"i64\": 9007199254740993,"
      " \"u64\": \"18446744073709551615\", \"f64\": \"-Infinity\", \"v\": null}";
  const char *want =
      "0000000006000100000000000000000000c08782feffdfff0000000000000000"
      "fffff73a5e2733060000000000000000000000000000f23f0100000052000000"
      "c3a9eda0bdedb8800a00000000000000";
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Defaults_dyn, json, &c, &st)) << err.message;
  ASSERT_EQ(0, capn_set_root(&c, st));
  capn_text t = capn_dyn_get_text(st, need(&Defaults_dyn, "t"));
  ASSERT_EQ(9, t.len);
  EXPECT_EQ(0, memcmp(t.str, "\xc3\xa9\xed\xa0\xbd\xed\xb8\x80\n", 9));
  EXPECT_EQ(9007199254740992ll,
            capn_dyn_bits_to_i64(need(&Defaults_dyn, "i64"),
                                capn_dyn_get_bits(st, need(&Defaults_dyn, "i64"))));
  std::string got = canonical(&c);
  EXPECT_EQ(want, hex_of(got));
  capn_free(&c);
}

TEST(JsonParity, PrettyJsonMatchesConvertBinaryJson) {
  struct capn c;
  capn_ptr st;
  const char *text =
      "(f32 = [0.1, -0.0, nan, inf], f64 = [1e-5, -0.0], b = [true, false], v = [void])";
  const char *pretty =
      "{ \"v\": [null],\n"
      "  \"b\": [true, false],\n"
      "  \"f32\": [0.10000000149011612, -0, \"NaN\", \"Infinity\"],\n"
      "  \"f64\": [1e-05, -0] }";
  clear_err();
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_text(&Lists_dyn, text, strlen(text), capn_root(&c).seg, &st, &err))
      << err.message;
  char *wide = capn_dyn_to_json(&Lists_dyn, st, 0);
  ASSERT_NE(nullptr, wide);
  EXPECT_EQ(pretty, std::string(wide));
  free(wide);
  capn_free(&c);
}

TEST(JsonParity, CompactJsonStaysByteIdentical) {
  struct capn c;
  capn_ptr st;
  const char *text =
      "(f32 = [0.1, -0.0, nan, inf], f64 = [1e-5, -0.0], b = [true, false], v = [void])";
  const char *compact =
      "{\"v\":[null],\"b\":[true,false],\"f32\":[0.10000000149011612,-0,\"NaN\",\"Infinity\"],"
      "\"f64\":[1e-05,-0]}";
  clear_err();
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_text(&Lists_dyn, text, strlen(text), capn_root(&c).seg, &st, &err))
      << err.message;
  char *tight = capn_dyn_to_json(&Lists_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, tight);
  EXPECT_EQ(compact, std::string(tight));
  free(tight);
  capn_free(&c);
}

TEST(JsonParity, ShortPrettyObjectsStayOneLine) {
  struct capn c;
  capn_ptr st;
  const char *unions = "(before = 1, c = (x = 5, y = 6))";
  const char *one_line =
      "{\"before\": 1, \"after\": 0, \"mid\": {\"p\": false}, "
      "\"grp\": {\"m\": 3, \"inner\": {\"z\": true}}, \"c\": {\"x\": \"5\", \"y\": \"6\"}}";
  clear_err();
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_text(&Unions_dyn, unions, strlen(unions), capn_root(&c).seg, &st, &err))
      << err.message;
  char *wide = capn_dyn_to_json(&Unions_dyn, st, 0);
  ASSERT_NE(nullptr, wide);
  EXPECT_EQ(one_line, std::string(wide));
  free(wide);
  capn_free(&c);
}

TEST(JsonParity, FlattenedUnionValueWaitsForItsTag) {
  struct capn c;
  capn_ptr st;
  const char *doc =
      "{\"full_name\": \"A\", \"hue\": \"verde\", \"b64\": \"YWI=\", \"hx\": \"61\","
      " \"kind\": \"t\", \"payload\": \"zz\"}";
  const char *want =
      "000000000300090000000100000000000000000000000000000001000000000021000000"
      "120000000000000000000000000000000000000000000000000000000000000000000000"
      "000000000000000000000000000000000900000012000000090000000a00000041000000"
      "0000000061620000000000006100000000000000";

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"payload\":\"zz\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_struct *tagged = need(&Doc_dyn, "tagged")->type.st;
    const struct capn_dyn_field *left = need(tagged, "left");
    EXPECT_EQ(0, capn_dyn_has(tagged, st, left));
  }
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"kind\":\"t\",\"payload\":\"zz\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_field *arm = need(&Doc_dyn, "t");
    const struct capn_dyn_struct *tagged = need(&Doc_dyn, "tagged")->type.st;
    EXPECT_EQ((int) arm->discriminant, capn_dyn_which(&Doc_dyn, st));
    EXPECT_EQ(0, capn_dyn_has(tagged, st, need(tagged, "left")));
  }
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, doc, &c, &st)) << err.message;
  ASSERT_EQ(0, capn_set_root(&c, st));
  EXPECT_EQ(std::string(want), hex_of(canonical(&c)));
  capn_free(&c);
}

TEST(JsonParity, UntaggedFlattenedUnionMatchesCppCanonical) {
  struct capn c;
  capn_ptr st;
  /* capnp convert json:canonical, Cap'n Proto C++ 1.4.0. */
  const char *arm_empty = "fcffffff00000000";
  const char *box_empty = "0000000000000100fcffffff00000000";

  ASSERT_EQ(0, decode(&ArmBox_dyn, "{\"value\":\"zz\"}", &c, &st)) << err.message;
  EXPECT_EQ(0, capn_dyn_which(&ArmBox_dyn, st));
  {
    const struct capn_dyn_field *bar = need(&ArmBox_dyn, "bar");
    capn_ptr p = capn_dyn_get_ptr(st, bar);
    EXPECT_EQ(CAPN_NULL, p.type);
    EXPECT_EQ(0, capn_dyn_has(&ArmBox_dyn, st, bar));
  }
  ASSERT_EQ(0, capn_set_root(&c, st));
  EXPECT_EQ(arm_empty, hex_of(canonical(&c)));
  capn_free(&c);

  ASSERT_EQ(0, decode(&ArmBox_dyn, "{\"type\":\"bar\",\"value\":\"zz\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_field *bar = need(&ArmBox_dyn, "bar");
    const struct capn_dyn_struct *pay = bar->type.st;
    capn_ptr p = capn_dyn_get_ptr(st, bar);
    capn_text t;
    EXPECT_EQ((int) bar->discriminant, capn_dyn_which(&ArmBox_dyn, st));
    ASSERT_NE(CAPN_NULL, p.type);
    t = capn_dyn_get_text(p, need(pay, "value"));
    EXPECT_EQ(std::string("zz"), std::string(t.str ? t.str : "", (size_t) t.len));
  }
  capn_free(&c);

  ASSERT_EQ(0, decode(&BoxU_dyn, "{\"payload\":\"zz\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_field *box = need(&BoxU_dyn, "box");
    const struct capn_dyn_struct *inner = box->type.st;
    capn_ptr p = capn_dyn_get_ptr(st, box);
    capn_text t;
    ASSERT_NE(CAPN_NULL, p.type);
    EXPECT_EQ(0, capn_dyn_which(inner, p));
    t = capn_dyn_get_text(p, need(inner, "left"));
    EXPECT_EQ(0, t.len);
  }
  ASSERT_EQ(0, capn_set_root(&c, st));
  EXPECT_EQ(box_empty, hex_of(canonical(&c)));
  capn_free(&c);

  ASSERT_EQ(0, decode(&BoxU_dyn, "{\"kind\":\"left\",\"payload\":\"zz\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_field *box = need(&BoxU_dyn, "box");
    capn_ptr p = capn_dyn_get_ptr(st, box);
    const struct capn_dyn_struct *inner = box->type.st;
    capn_text t;
    ASSERT_NE(CAPN_NULL, p.type);
    t = capn_dyn_get_text(p, need(inner, "left"));
    EXPECT_EQ(std::string("zz"), std::string(t.str ? t.str : "", (size_t) t.len));
  }
  capn_free(&c);
}

TEST(JsonParity, FlattenedUnionTagAndValueStay) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode(&Doc_dyn, "{\"tagged\":\"left\",\"payload\":\"zz\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_struct *tagged = need(&Doc_dyn, "tagged")->type.st;
    const struct capn_dyn_field *left = need(tagged, "left");
    EXPECT_EQ(1, capn_dyn_has(tagged, st, left));
    capn_text t = capn_dyn_get_text(st, left);
    EXPECT_EQ(std::string("zz"), std::string(t.str, t.len));
  }
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"payload\":\"zz\",\"tagged\":\"left\"}", &c, &st)) << err.message;
  {
    const struct capn_dyn_struct *tagged = need(&Doc_dyn, "tagged")->type.st;
    capn_text t = capn_dyn_get_text(st, need(tagged, "left"));
    EXPECT_EQ(std::string("zz"), std::string(t.str, t.len));
  }
  capn_free(&c);
}

TEST(JsonParity, JsonNameRejectsTheSchemaName) {
  struct capn c;
  capn_ptr st;

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"hue\":\"verde\"}", &c, &st)) << err.message;
  EXPECT_EQ(1u, capn_dyn_get_bits(st, need(&Doc_dyn, "hue")));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"hue\":\"red\"}", &c, &st)) << err.message;
  EXPECT_EQ(0u, capn_dyn_get_bits(st, need(&Doc_dyn, "hue")));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"hue\":\"blue\"}", &c, &st)) << err.message;
  EXPECT_EQ(2u, capn_dyn_get_bits(st, need(&Doc_dyn, "hue")));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"hue\":1}", &c, &st)) << err.message;
  EXPECT_EQ(1u, capn_dyn_get_bits(st, need(&Doc_dyn, "hue")));
  capn_free(&c);

  ASSERT_NE(0, decode(&Doc_dyn, "{\"hue\":\"green\"}", &c, &st));
  EXPECT_NE('\0', err.message[0]);
  capn_free(&c);
}

TEST(JsonParity, TagAfterValueClearsTheMember) {
  struct capn c;
  capn_ptr st;
  const char *kept = "000000000200000000000000000000000000000001000000";
  const char *cleared = "fcffffff00000000";

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"kind\":\"n\",\"n\":1}", &c, &st)) << err.message;
  EXPECT_EQ(1u, capn_dyn_get_bits(st, need(&Doc_dyn, "n")));
  ASSERT_EQ(0, capn_set_root(&c, st));
  EXPECT_EQ(std::string(kept), hex_of(canonical(&c)));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"n\":1,\"kind\":\"n\"}", &c, &st)) << err.message;
  EXPECT_EQ(0u, capn_dyn_get_bits(st, need(&Doc_dyn, "n")));
  EXPECT_EQ(0, capn_dyn_which(&Doc_dyn, st));
  ASSERT_EQ(0, capn_set_root(&c, st));
  EXPECT_EQ(std::string(cleared), hex_of(canonical(&c)));
  capn_free(&c);
}

TEST(JsonParity, UnknownDiscriminatorLeavesTheDefault) {
  struct capn c;
  capn_ptr st;
  const char *empty = "fcffffff00000000";

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"kind\":\"missing\"}", &c, &st)) << err.message;
  EXPECT_EQ(0u, capn_dyn_get_bits(st, need(&Doc_dyn, "n")));
  EXPECT_EQ(0, capn_dyn_which(&Doc_dyn, st));
  ASSERT_EQ(0, capn_set_root(&c, st));
  EXPECT_EQ(std::string(empty), hex_of(canonical(&c)));
  capn_free(&c);

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"kind\":\"n\",\"n\":1}", &c, &st)) << err.message;
  EXPECT_EQ(1u, capn_dyn_get_bits(st, need(&Doc_dyn, "n")));
  capn_free(&c);

  ASSERT_NE(0, decode(&Doc_dyn, "{\"kind\":1}", &c, &st));
  EXPECT_NE('\0', err.message[0]);
  capn_free(&c);
}

// Union tag 0xffff selects no member. Expected strings come from
// Cap'n Proto C++ 1.6.1 JsonCodec with handleByAnnotation.
TEST(JsonParity, UnionTagFfffSelectsNoMember) {
  struct capn c;
  capn_ptr st;
  char *j;
  char *t;

  ASSERT_EQ(0, decode(&Doc_dyn, "{\"full_name\":\"hi\",\"age\":4}", &c, &st)) << err.message;
  ASSERT_EQ(0, capn_write16(st, 2, 0xffff));
  j = capn_dyn_to_json(&Doc_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, j);
  EXPECT_STREQ("{\"full_name\":\"hi\",\"age\":4,\"foo\":0,\"p.bee\":0,\"tagged\":\"left\","
               "\"payload\":\"\",\"hue\":\"red\",\"nest\":{}}", j);
  free(j);
  EXPECT_EQ(0, c.decode_err);
  capn_free(&c);

  ASSERT_EQ(0, decode(&Unions_dyn, "{\"before\":7}", &c, &st)) << err.message;
  ASSERT_EQ(0, capn_write16(st, 6, 0xffff));
  j = capn_dyn_to_json(&Unions_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, j);
  EXPECT_STREQ("{\"before\":7,\"after\":0,\"mid\":{\"p\":false},"
               "\"grp\":{\"m\":3,\"inner\":{\"z\":true}}}", j);
  free(j);
  t = capn_dyn_to_text(&Unions_dyn, st);
  ASSERT_NE(nullptr, t);
  EXPECT_STREQ("(before = 7, after = 0, mid = (p = false), grp = (m = 3, inner = (z = true)))", t);
  free(t);
  capn_free(&c);
}

// A JSON string for Float32 or Float64 is read as kj parseAs<double>
// reads it, which in the C locale is strtod over the whole string. Expected bits
// come from Cap'n Proto C++ 1.6.1 JsonCodec with handleByAnnotation.
TEST(JsonParity, QuotedFloatsParseLikeStrtod) {
  struct Row {
    const char *json;
    int fails;
    uint64_t bits;
  };
  static const Row rows[] = {
      {"{\"f64\":\"1.5\"}", 0, 0x3ff8000000000000ull},
      {"{\"f32\":\"1.5\"}", 0, 0x3fc00000u},
      {"{\"f64\":\"1e3\"}", 0, 0x408f400000000000ull},
      {"{\"f32\":\"1e3\"}", 0, 0x447a0000u},
      {"{\"f64\":\" 1.5\"}", 0, 0x3ff8000000000000ull},
      {"{\"f32\":\" 1.5\"}", 0, 0x3fc00000u},
      {"{\"f64\":\"1.5 \"}", 1, 0},
      {"{\"f32\":\"1.5 \"}", 1, 0},
      {"{\"f64\":\"0x1p3\"}", 0, 0x4020000000000000ull},
      {"{\"f32\":\"0x1p3\"}", 0, 0x41000000u},
      {"{\"f64\":\"0X1P-2\"}", 0, 0x3fd0000000000000ull},
      {"{\"f32\":\"0X1P-2\"}", 0, 0x3e800000u},
      {"{\"f64\":\"\"}", 1, 0},
      {"{\"f32\":\"\"}", 1, 0},
      {"{\"f64\":\" \"}", 1, 0},
      {"{\"f32\":\" \"}", 1, 0},
      {"{\"f64\":\"1.5x\"}", 1, 0},
      {"{\"f32\":\"1.5x\"}", 1, 0},
      {"{\"f64\":\"nan\"}", 0, 0x7ff8000000000000ull},
      {"{\"f32\":\"nan\"}", 0, 0x7fc00000u},
      {"{\"f64\":\"NaN\"}", 0, 0x7ff8000000000000ull},
      {"{\"f32\":\"NaN\"}", 0, 0x7fc00000u},
      {"{\"f64\":\"NAN\"}", 0, 0x7ff8000000000000ull},
      {"{\"f32\":\"NAN\"}", 0, 0x7fc00000u},
      {"{\"f64\":\"inf\"}", 0, 0x7ff0000000000000ull},
      {"{\"f32\":\"inf\"}", 0, 0x7f800000u},
      {"{\"f64\":\"-inf\"}", 0, 0xfff0000000000000ull},
      {"{\"f32\":\"-inf\"}", 0, 0xff800000u},
      {"{\"f64\":\"Infinity\"}", 0, 0x7ff0000000000000ull},
      {"{\"f32\":\"Infinity\"}", 0, 0x7f800000u},
      {"{\"f64\":\"-Infinity\"}", 0, 0xfff0000000000000ull},
      {"{\"f32\":\"-Infinity\"}", 0, 0xff800000u},
      {"{\"f64\":\"INFINITY\"}", 0, 0x7ff0000000000000ull},
      {"{\"f32\":\"INFINITY\"}", 0, 0x7f800000u},
      {"{\"f64\":\"infinity\"}", 0, 0x7ff0000000000000ull},
      {"{\"f32\":\"infinity\"}", 0, 0x7f800000u},
      {"{\"f64\":\"+1.5\"}", 0, 0x3ff8000000000000ull},
      {"{\"f32\":\"+1.5\"}", 0, 0x3fc00000u},
      {"{\"f64\":\"-0\"}", 0, 0x8000000000000000ull},
      {"{\"f32\":\"-0\"}", 0, 0x80000000u},
      {"{\"f64\":\"\\t1.5\"}", 0, 0x3ff8000000000000ull},
      {"{\"f32\":\"\\t1.5\"}", 0, 0x3fc00000u},
      {"{\"f64\":\"\\n1.5\"}", 0, 0x3ff8000000000000ull},
      {"{\"f32\":\"\\n1.5\"}", 0, 0x3fc00000u},
      {"{\"f64\":\"\\u000b1.5\"}", 0, 0x3ff8000000000000ull},
      {"{\"f32\":\"\\u000b1.5\"}", 0, 0x3fc00000u},
      {"{\"f64\":\".5\"}", 0, 0x3fe0000000000000ull},
      {"{\"f32\":\".5\"}", 0, 0x3f000000u},
      {"{\"f64\":\"5.\"}", 0, 0x4014000000000000ull},
      {"{\"f32\":\"5.\"}", 0, 0x40a00000u},
      {"{\"f64\":\"0x\"}", 1, 0},
      {"{\"f32\":\"0x\"}", 1, 0},
      {"{\"f64\":\"1,5\"}", 1, 0},
      {"{\"f32\":\"1,5\"}", 1, 0},
      {"{\"f64\":\"1e\"}", 1, 0},
      {"{\"f32\":\"1e\"}", 1, 0},
      {"{\"f64\":\"1e999\"}", 0, 0x7ff0000000000000ull},
      {"{\"f32\":\"1e999\"}", 0, 0x7f800000u},
      {"{\"f64\":\"-1e999\"}", 0, 0xfff0000000000000ull},
      {"{\"f32\":\"-1e999\"}", 0, 0xff800000u},
      {"{\"f64\":\"1e-400\"}", 0, 0x0000000000000000ull},
      {"{\"f32\":\"1e-400\"}", 0, 0x00000000u},
      {"{\"f64\":\"3.4028236e38\"}", 0, 0x47effffff514a7bcull},
      {"{\"f32\":\"3.4028236e38\"}", 0, 0x7f800000u},
      {"{\"f64\":\"1_0\"}", 1, 0},
      {"{\"f32\":\"1_0\"}", 1, 0},
      {"{\"f64\":\"0x1.8p1\"}", 0, 0x4008000000000000ull},
      {"{\"f32\":\"0x1.8p1\"}", 0, 0x40400000u},
      {"{\"f64\":\"1e+3\"}", 0, 0x408f400000000000ull},
      {"{\"f32\":\"1e+3\"}", 0, 0x447a0000u},
      {"{\"f64\":\"--1\"}", 1, 0},
      {"{\"f32\":\"--1\"}", 1, 0},
      {"{\"f64\":\"0x.8\"}", 0, 0x3fe0000000000000ull},
      {"{\"f32\":\"0x.8\"}", 0, 0x3f000000u},
      {"{\"f64\":\"\\u0661\"}", 1, 0},
      {"{\"f32\":\"\\u0661\"}", 1, 0},
      {"{\"f64\":null}", 0, 0x7ff8000000000000ull},
      {"{\"f32\":null}", 0, 0x7fc00000u},
  };
  const struct capn_dyn_field *f32 = need(&Defaults_dyn, "f32");
  const struct capn_dyn_field *f64 = need(&Defaults_dyn, "f64");

  for (const Row &r : rows) {
    struct capn c;
    capn_ptr st;
    int rc = decode(&Defaults_dyn, r.json, &c, &st);
    if (r.fails) {
      EXPECT_NE(0, rc) << r.json;
    } else {
      EXPECT_EQ(0, rc) << r.json << " " << err.message;
      if (rc == 0) {
        const struct capn_dyn_field *f = strstr(r.json, "f32") != NULL ? f32 : f64;
        EXPECT_EQ(r.bits, capn_dyn_get_bits(st, f)) << r.json;
      }
    }
    capn_free(&c);
  }
}

namespace {

// Sets the first of names that loads. When none is installed and
// localedef is on the path, generates names[0] into a scratch LOCPATH,
// which glibc reads again on each setlocale.
int remove_entry(const char *path, const struct stat *, int, struct FTW *) {
  return remove(path);
}

struct ScopedLocale {
  std::string saved;
  std::string dir;
  std::string old_locpath;
  bool had_locpath = false;
  bool set_locpath = false;
  bool ok = false;
  explicit ScopedLocale(std::initializer_list<const char *> names) {
    saved = setlocale(LC_ALL, NULL);
    for (const char *n : names)
      if (setlocale(LC_ALL, n) != NULL) {
        ok = true;
        return;
      }
#if defined(__GLIBC__)
    // Only glibc reads a locale that localedef wrote under LOCPATH.
    const char *name = *names.begin();
    char tmpl[] = "/tmp/capn-locale-XXXXXX";
    if (mkdtemp(tmpl) == NULL)
      return;
    dir = tmpl;
    std::string base(name, strcspn(name, "."));
    std::string cmd = "localedef -i " + base + " -f UTF-8 " + dir + "/" + name +
                      " >/dev/null 2>&1";
    if (system(cmd.c_str()) != 0)
      return;
    if (const char *lp = getenv("LOCPATH")) {
      had_locpath = true;
      old_locpath = lp;
    }
    setenv("LOCPATH", dir.c_str(), 1);
    set_locpath = true;
    ok = setlocale(LC_ALL, name) != NULL;
#endif
  }
  // LOCPATH goes back first: under glibc a set LOCPATH hides the system
  // locales, so the saved locale would not load again.
  ~ScopedLocale() {
    if (set_locpath) {
      if (had_locpath)
        setenv("LOCPATH", old_locpath.c_str(), 1);
      else
        unsetenv("LOCPATH");
    }
    if (setlocale(LC_ALL, saved.c_str()) == NULL)
      ADD_FAILURE() << "could not restore locale " << saved;
    if (!dir.empty() && nftw(dir.c_str(), remove_entry, 8, FTW_DEPTH | FTW_PHYS) != 0)
      ADD_FAILURE() << "could not remove " << dir;
  }
};

struct LocaleRow {
  const char *s;
  int fails;
  uint64_t bits;
};

void check_quoted_floats(const LocaleRow *rows, size_t n) {
  const struct capn_dyn_field *f64 = need(&Defaults_dyn, "f64");
  for (size_t i = 0; i < n; i++) {
    std::string doc = std::string("{\"f64\":\"") + rows[i].s + "\"}";
    struct capn c;
    capn_ptr st;
    int rc = decode(&Defaults_dyn, doc.c_str(), &c, &st);
    if (rows[i].fails) {
      EXPECT_NE(0, rc) << doc;
    } else {
      EXPECT_EQ(0, rc) << doc << " " << err.message;
      if (rc == 0) {
        EXPECT_EQ(rows[i].bits, capn_dyn_get_bits(st, f64)) << doc;
      }
    }
    capn_free(&c);
  }
}

}  // namespace

// A quoted float goes through kj parseAs<double>, which Cap'n Proto C++
// 1.6.1 runs as strtod in the process locale and, when that stops at a
// '.', again with that '.' replaced by the locale's radix. The rows are
// what C++ 1.6.1 returns under de_DE.UTF-8. Numbers that are not quoted
// and printed numbers keep the '.' radix.
TEST(JsonParity, QuotedFloatsFollowTheProcessLocale) {
  ScopedLocale loc({"de_DE.UTF-8", "de_DE.utf8"});
  if (!loc.ok)
    GTEST_SKIP() << "no de_DE locale and no localedef";
  char probe[16];
  snprintf(probe, sizeof probe, "%.1f", 1.5);
  ASSERT_STREQ("1,5", probe);
  static const LocaleRow rows[] = {
      {"0.75", 0, 0x3fe8000000000000ull},  {"0,75", 0, 0x3fe8000000000000ull},
      {",5", 0, 0x3fe0000000000000ull},    {".5", 0, 0x3fe0000000000000ull},
      {"1,5e3", 0, 0x4097700000000000ull}, {" 1,5", 0, 0x3ff8000000000000ull},
      {"1,e5", 0, 0x40f86a0000000000ull},  {"1,5 ", 1, 0},
      {"1,5.25", 1, 0},                    {"1.5,25", 1, 0},
      {"12,345.6", 1, 0},
  };
  check_quoted_floats(rows, sizeof rows / sizeof rows[0]);

  const struct capn_dyn_field *f64 = need(&Defaults_dyn, "f64");
  struct capn c;
  capn_ptr st;
  EXPECT_NE(0, decode(&Defaults_dyn, "{\"f64\":0,75}", &c, &st));
  capn_free(&c);
  ASSERT_EQ(0, decode(&Defaults_dyn, "{\"f64\":2.5}", &c, &st)) << err.message;
  EXPECT_EQ(0x4004000000000000ull, capn_dyn_get_bits(st, f64));
  char *j = capn_dyn_to_json(&Defaults_dyn, st, CAPN_DYN_COMPACT);
  ASSERT_NE(nullptr, j);
  EXPECT_NE(nullptr, strstr(j, "\"f64\":2.5,")) << j;
  EXPECT_NE(nullptr, strstr(j, "\"f32\":1.5,")) << j;
  free(j);
  char *t = capn_dyn_to_text(&Defaults_dyn, st);
  ASSERT_NE(nullptr, t);
  EXPECT_NE(nullptr, strstr(t, "f64 = 2.5,")) << t;
  free(t);
  capn_free(&c);
  capn_init_malloc(&c);
  EXPECT_EQ(0, capn_dyn_from_text(&Defaults_dyn, "(f64 = 0.75)", 12, capn_root(&c).seg, &st, &err))
      << err.message;
  EXPECT_EQ(0x3fe8000000000000ull, capn_dyn_get_bits(st, f64));
  capn_free(&c);
}

#if defined(__GLIBC__)
// The glibc ps_AF radix is U+066B, 2 bytes in UTF-8. The rows are what
// Cap'n Proto C++ 1.6.1 returns under ps_AF.UTF-8.
TEST(JsonParity, QuotedFloatsTakeAMultiByteRadix) {
  ScopedLocale loc({"ps_AF.UTF-8", "ps_AF.utf8"});
  if (!loc.ok)
    GTEST_SKIP() << "no ps_AF locale and no localedef";
  static const LocaleRow rows[] = {
      {"1\xd9\xab" "5", 0, 0x3ff8000000000000ull}, {"\xd9\xab" "5", 0, 0x3fe0000000000000ull},
      {"0.75", 0, 0x3fe8000000000000ull},          {"0,75", 1, 0},
      {"1\xd9\xab" "5.0", 1, 0},                   {"1.\xd9\xab" "5", 1, 0},
  };
  check_quoted_floats(rows, sizeof rows / sizeof rows[0]);
}
#endif

namespace {

int decode_text(const struct capn_dyn_struct *s, const char *text, struct capn *c, capn_ptr *st) {
  clear_err();
  capn_init_malloc(c);
  return capn_dyn_from_text(s, text, strlen(text), capn_root(c).seg, st, &err);
}

}  // namespace

// Text integer literals wrap modulo 2^64 and are then range-checked, as
// the Cap'n Proto C++ 1.6.1 lexer reads them; a float field takes the
// wrapped integer. Expected bits come from C++ 1.6.1 TextCodec.
TEST(TextParity, IntegerLiteralsWrapModulo2To64) {
  struct Row {
    const char *field;
    const char *literal;
    int fails;
    uint64_t bits;
  };
  static const Row rows[] = {
      {"i8", "18446744073709551616", 0, 0x0ull},
      {"i8", "18446744073709551617", 0, 0x1ull},
      {"i8", "18446744073709551743", 0, 0x7full},
      {"i8", "18446744073709551744", 1, 0},
      {"i8", "18446744073709551871", 1, 0},
      {"i8", "18446744073709551872", 1, 0},
      {"i8", "36893488147419103235", 0, 0x3ull},
      {"i8", "1000000000000000000000000000000", 1, 0},
      {"i8", "-18446744073709551616", 0, 0x0ull},
      {"i8", "-18446744073709551617", 0, 0xffull},
      {"i8", "-18446744073709551744", 0, 0x80ull},
      {"i8", "-18446744073709551745", 1, 0},
      {"i8", "-9223372036854775808", 1, 0},
      {"i8", "-9223372036854775809", 1, 0},
      {"i8", "18446744073709551615", 1, 0},
      {"i8", "0x10000000000000001", 0, 0x1ull},
      {"i8", "0x10000000000000005", 0, 0x5ull},
      {"i8", "02000000000000000000001", 0, 0x1ull},
      {"i8", "02000000000000000000007", 0, 0x7ull},
      {"i8", "-0x10000000000000001", 0, 0xffull},
      {"i8", "-02000000000000000000001", 0, 0xffull},
      {"i8", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"i16", "18446744073709551616", 0, 0x0ull},
      {"i16", "18446744073709551617", 0, 0x1ull},
      {"i16", "18446744073709551743", 0, 0x7full},
      {"i16", "18446744073709551744", 0, 0x80ull},
      {"i16", "18446744073709551871", 0, 0xffull},
      {"i16", "18446744073709551872", 0, 0x100ull},
      {"i16", "36893488147419103235", 0, 0x3ull},
      {"i16", "1000000000000000000000000000000", 1, 0},
      {"i16", "-18446744073709551616", 0, 0x0ull},
      {"i16", "-18446744073709551617", 0, 0xffffull},
      {"i16", "-18446744073709551744", 0, 0xff80ull},
      {"i16", "-18446744073709551745", 0, 0xff7full},
      {"i16", "-9223372036854775808", 1, 0},
      {"i16", "-9223372036854775809", 1, 0},
      {"i16", "18446744073709551615", 1, 0},
      {"i16", "0x10000000000000001", 0, 0x1ull},
      {"i16", "0x10000000000000005", 0, 0x5ull},
      {"i16", "02000000000000000000001", 0, 0x1ull},
      {"i16", "02000000000000000000007", 0, 0x7ull},
      {"i16", "-0x10000000000000001", 0, 0xffffull},
      {"i16", "-02000000000000000000001", 0, 0xffffull},
      {"i16", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"i32", "18446744073709551616", 0, 0x0ull},
      {"i32", "18446744073709551617", 0, 0x1ull},
      {"i32", "18446744073709551743", 0, 0x7full},
      {"i32", "18446744073709551744", 0, 0x80ull},
      {"i32", "18446744073709551871", 0, 0xffull},
      {"i32", "18446744073709551872", 0, 0x100ull},
      {"i32", "36893488147419103235", 0, 0x3ull},
      {"i32", "1000000000000000000000000000000", 1, 0},
      {"i32", "-18446744073709551616", 0, 0x0ull},
      {"i32", "-18446744073709551617", 0, 0xffffffffull},
      {"i32", "-18446744073709551744", 0, 0xffffff80ull},
      {"i32", "-18446744073709551745", 0, 0xffffff7full},
      {"i32", "-9223372036854775808", 1, 0},
      {"i32", "-9223372036854775809", 1, 0},
      {"i32", "18446744073709551615", 1, 0},
      {"i32", "0x10000000000000001", 0, 0x1ull},
      {"i32", "0x10000000000000005", 0, 0x5ull},
      {"i32", "02000000000000000000001", 0, 0x1ull},
      {"i32", "02000000000000000000007", 0, 0x7ull},
      {"i32", "-0x10000000000000001", 0, 0xffffffffull},
      {"i32", "-02000000000000000000001", 0, 0xffffffffull},
      {"i32", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"i64", "18446744073709551616", 0, 0x0ull},
      {"i64", "18446744073709551617", 0, 0x1ull},
      {"i64", "18446744073709551743", 0, 0x7full},
      {"i64", "18446744073709551744", 0, 0x80ull},
      {"i64", "18446744073709551871", 0, 0xffull},
      {"i64", "18446744073709551872", 0, 0x100ull},
      {"i64", "36893488147419103235", 0, 0x3ull},
      {"i64", "1000000000000000000000000000000", 0, 0x4674edea40000000ull},
      {"i64", "-18446744073709551616", 0, 0x0ull},
      {"i64", "-18446744073709551617", 0, 0xffffffffffffffffull},
      {"i64", "-18446744073709551744", 0, 0xffffffffffffff80ull},
      {"i64", "-18446744073709551745", 0, 0xffffffffffffff7full},
      {"i64", "-9223372036854775808", 0, 0x8000000000000000ull},
      {"i64", "-9223372036854775809", 1, 0},
      {"i64", "18446744073709551615", 1, 0},
      {"i64", "0x10000000000000001", 0, 0x1ull},
      {"i64", "0x10000000000000005", 0, 0x5ull},
      {"i64", "02000000000000000000001", 0, 0x1ull},
      {"i64", "02000000000000000000007", 0, 0x7ull},
      {"i64", "-0x10000000000000001", 0, 0xffffffffffffffffull},
      {"i64", "-02000000000000000000001", 0, 0xffffffffffffffffull},
      {"i64", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"u8", "18446744073709551616", 0, 0x0ull},
      {"u8", "18446744073709551617", 0, 0x1ull},
      {"u8", "18446744073709551743", 0, 0x7full},
      {"u8", "18446744073709551744", 0, 0x80ull},
      {"u8", "18446744073709551871", 0, 0xffull},
      {"u8", "18446744073709551872", 1, 0},
      {"u8", "36893488147419103235", 0, 0x3ull},
      {"u8", "1000000000000000000000000000000", 1, 0},
      {"u8", "-18446744073709551616", 0, 0x0ull},
      {"u8", "-18446744073709551617", 1, 0},
      {"u8", "-18446744073709551744", 1, 0},
      {"u8", "-18446744073709551745", 1, 0},
      {"u8", "-9223372036854775808", 1, 0},
      {"u8", "-9223372036854775809", 1, 0},
      {"u8", "18446744073709551615", 1, 0},
      {"u8", "0x10000000000000001", 0, 0x1ull},
      {"u8", "0x10000000000000005", 0, 0x5ull},
      {"u8", "02000000000000000000001", 0, 0x1ull},
      {"u8", "02000000000000000000007", 0, 0x7ull},
      {"u8", "-0x10000000000000001", 1, 0},
      {"u8", "-02000000000000000000001", 1, 0},
      {"u8", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"u16", "18446744073709551616", 0, 0x0ull},
      {"u16", "18446744073709551617", 0, 0x1ull},
      {"u16", "18446744073709551743", 0, 0x7full},
      {"u16", "18446744073709551744", 0, 0x80ull},
      {"u16", "18446744073709551871", 0, 0xffull},
      {"u16", "18446744073709551872", 0, 0x100ull},
      {"u16", "36893488147419103235", 0, 0x3ull},
      {"u16", "1000000000000000000000000000000", 1, 0},
      {"u16", "-18446744073709551616", 0, 0x0ull},
      {"u16", "-18446744073709551617", 1, 0},
      {"u16", "-18446744073709551744", 1, 0},
      {"u16", "-18446744073709551745", 1, 0},
      {"u16", "-9223372036854775808", 1, 0},
      {"u16", "-9223372036854775809", 1, 0},
      {"u16", "18446744073709551615", 1, 0},
      {"u16", "0x10000000000000001", 0, 0x1ull},
      {"u16", "0x10000000000000005", 0, 0x5ull},
      {"u16", "02000000000000000000001", 0, 0x1ull},
      {"u16", "02000000000000000000007", 0, 0x7ull},
      {"u16", "-0x10000000000000001", 1, 0},
      {"u16", "-02000000000000000000001", 1, 0},
      {"u16", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"u32", "18446744073709551616", 0, 0x0ull},
      {"u32", "18446744073709551617", 0, 0x1ull},
      {"u32", "18446744073709551743", 0, 0x7full},
      {"u32", "18446744073709551744", 0, 0x80ull},
      {"u32", "18446744073709551871", 0, 0xffull},
      {"u32", "18446744073709551872", 0, 0x100ull},
      {"u32", "36893488147419103235", 0, 0x3ull},
      {"u32", "1000000000000000000000000000000", 1, 0},
      {"u32", "-18446744073709551616", 0, 0x0ull},
      {"u32", "-18446744073709551617", 1, 0},
      {"u32", "-18446744073709551744", 1, 0},
      {"u32", "-18446744073709551745", 1, 0},
      {"u32", "-9223372036854775808", 1, 0},
      {"u32", "-9223372036854775809", 1, 0},
      {"u32", "18446744073709551615", 1, 0},
      {"u32", "0x10000000000000001", 0, 0x1ull},
      {"u32", "0x10000000000000005", 0, 0x5ull},
      {"u32", "02000000000000000000001", 0, 0x1ull},
      {"u32", "02000000000000000000007", 0, 0x7ull},
      {"u32", "-0x10000000000000001", 1, 0},
      {"u32", "-02000000000000000000001", 1, 0},
      {"u32", "0x1fffffffffffffffffffffffffffff", 1, 0},
      {"u64", "18446744073709551616", 0, 0x0ull},
      {"u64", "18446744073709551617", 0, 0x1ull},
      {"u64", "18446744073709551743", 0, 0x7full},
      {"u64", "18446744073709551744", 0, 0x80ull},
      {"u64", "18446744073709551871", 0, 0xffull},
      {"u64", "18446744073709551872", 0, 0x100ull},
      {"u64", "36893488147419103235", 0, 0x3ull},
      {"u64", "1000000000000000000000000000000", 0, 0x4674edea40000000ull},
      {"u64", "-18446744073709551616", 0, 0x0ull},
      {"u64", "-18446744073709551617", 1, 0},
      {"u64", "-18446744073709551744", 1, 0},
      {"u64", "-18446744073709551745", 1, 0},
      {"u64", "-9223372036854775808", 1, 0},
      {"u64", "-9223372036854775809", 1, 0},
      {"u64", "18446744073709551615", 0, 0xffffffffffffffffull},
      {"u64", "0x10000000000000001", 0, 0x1ull},
      {"u64", "0x10000000000000005", 0, 0x5ull},
      {"u64", "02000000000000000000001", 0, 0x1ull},
      {"u64", "02000000000000000000007", 0, 0x7ull},
      {"u64", "-0x10000000000000001", 1, 0},
      {"u64", "-02000000000000000000001", 1, 0},
      {"u64", "0x1fffffffffffffffffffffffffffff", 0, 0xffffffffffffffffull},
      {"f64", "18446744073709551616", 0, 0x0ull},
      {"f32", "18446744073709551616", 0, 0x0ull},
      {"f64", "18446744073709551617", 0, 0x3ff0000000000000ull},
      {"f32", "18446744073709551617", 0, 0x3f800000ull},
      {"f64", "18446744073709551743", 0, 0x405fc00000000000ull},
      {"f32", "18446744073709551743", 0, 0x42fe0000ull},
      {"f64", "18446744073709551744", 0, 0x4060000000000000ull},
      {"f32", "18446744073709551744", 0, 0x43000000ull},
      {"f64", "18446744073709551871", 0, 0x406fe00000000000ull},
      {"f32", "18446744073709551871", 0, 0x437f0000ull},
      {"f64", "18446744073709551872", 0, 0x4070000000000000ull},
      {"f32", "18446744073709551872", 0, 0x43800000ull},
      {"f64", "36893488147419103235", 0, 0x4008000000000000ull},
      {"f32", "36893488147419103235", 0, 0x40400000ull},
      {"f64", "1000000000000000000000000000000", 0, 0x43d19d3b7a900000ull},
      {"f32", "1000000000000000000000000000000", 0, 0x5e8ce9dcull},
      {"f64", "-18446744073709551616", 0, 0x0ull},
      {"f32", "-18446744073709551616", 0, 0x0ull},
      {"f64", "-18446744073709551617", 0, 0xbff0000000000000ull},
      {"f32", "-18446744073709551617", 0, 0xbf800000ull},
      {"f64", "-18446744073709551744", 0, 0xc060000000000000ull},
      {"f32", "-18446744073709551744", 0, 0xc3000000ull},
      {"f64", "-18446744073709551745", 0, 0xc060200000000000ull},
      {"f32", "-18446744073709551745", 0, 0xc3010000ull},
      {"f64", "-9223372036854775808", 0, 0xc3e0000000000000ull},
      {"f32", "-9223372036854775808", 0, 0xdf000000ull},
      {"f64", "-9223372036854775809", 1, 0},
      {"f32", "-9223372036854775809", 1, 0},
      {"f64", "18446744073709551615", 0, 0x43f0000000000000ull},
      {"f32", "18446744073709551615", 0, 0x5f800000ull},
      {"f64", "0x10000000000000001", 0, 0x3ff0000000000000ull},
      {"f32", "0x10000000000000001", 0, 0x3f800000ull},
      {"f64", "0x10000000000000005", 0, 0x4014000000000000ull},
      {"f32", "0x10000000000000005", 0, 0x40a00000ull},
      {"f64", "02000000000000000000001", 0, 0x3ff0000000000000ull},
      {"f32", "02000000000000000000001", 0, 0x3f800000ull},
      {"f64", "02000000000000000000007", 0, 0x401c000000000000ull},
      {"f32", "02000000000000000000007", 0, 0x40e00000ull},
      {"f64", "-0x10000000000000001", 0, 0xbff0000000000000ull},
      {"f32", "-0x10000000000000001", 0, 0xbf800000ull},
      {"f64", "-02000000000000000000001", 0, 0xbff0000000000000ull},
      {"f32", "-02000000000000000000001", 0, 0xbf800000ull},
      {"f64", "0x1fffffffffffffffffffffffffffff", 0, 0x43f0000000000000ull},
      {"f32", "0x1fffffffffffffffffffffffffffff", 0, 0x5f800000ull},
      {"u8", "-0", 0, 0x0ull},
      {"u64", "-0x0", 0, 0x0ull},
      {"i8", "0xF", 0, 0xfull},
      {"i8", "0x", 1, 0},
      {"i8", "09", 1, 0},
  };
  for (const Row &r : rows) {
    struct capn c;
    capn_ptr st;
    std::string text = std::string("(") + r.field + " = " + r.literal + ")";
    int rc = decode_text(&Defaults_dyn, text.c_str(), &c, &st);
    if (r.fails) {
      EXPECT_NE(0, rc) << text;
    } else {
      EXPECT_EQ(0, rc) << text << " " << err.message;
      if (rc == 0) {
        EXPECT_EQ(r.bits, capn_dyn_get_bits(st, need(&Defaults_dyn, r.field))) << text;
      }
    }
    capn_free(&c);
  }
}

namespace {

std::string node_chain(int wraps, const char *inner) {
  std::string s = inner;
  for (int i = 0; i < wraps; i++)
    s = "(kids = [" + s + "])";
  return s;
}

std::string next_chain(int wraps, const char *inner) {
  std::string s = inner;
  for (int i = 0; i < wraps; i++)
    s = "(next = " + s + ")";
  return s;
}

}  // namespace

// Cap'n Proto C++ 1.6.1 lexes text with at most 64 nested brackets of
// tokens: a bracket at depth 64 may only be empty. Accept and reject
// come from C++ 1.6.1 TextCodec.
TEST(TextParity, NestingStopsAtSixtyFourBrackets) {
  struct Row {
    const struct capn_dyn_struct *s;
    std::string text;
    int fails;
  };
  const Row rows[] = {
      {&Node_dyn, node_chain(31, "(label = \"x\")"), 0},
      {&Node_dyn, node_chain(31, "()"), 0},
      {&Node_dyn, node_chain(32, "(label = \"x\")"), 1},
      {&Node_dyn, node_chain(32, "()"), 1},
      {&Node_dyn, node_chain(31, "(kids = [])"), 0},
      {&Node_dyn, node_chain(31, "(kids = [ ])"), 0},
      {&Node_dyn, node_chain(31, "(kids = [ # c\n ])"), 0},
      {&Node_dyn, node_chain(31, "(label = \"a\", kids = [])"), 0},
      {&Node_dyn, node_chain(31, "(kids = [()])"), 1},
      {&RecEmpty_dyn, next_chain(62, "(a = 1)"), 0},
      {&RecEmpty_dyn, next_chain(63, "()"), 0},
      {&RecEmpty_dyn, next_chain(63, "(a = 1)"), 1},
      {&RecEmpty_dyn, next_chain(64, "()"), 1},
  };
  for (const Row &r : rows) {
    struct capn c;
    capn_ptr st;
    int rc = decode_text(r.s, r.text.c_str(), &c, &st);
    if (r.fails)
      EXPECT_NE(0, rc) << r.text.size() << " bytes";
    else
      EXPECT_EQ(0, rc) << r.text.size() << " bytes " << err.message;
    capn_free(&c);
  }
}

namespace {

std::string pretty_kids(int i, int levels) {
  if (i == levels - 1)
    return "(kids = [(n = 1)], n = 0)";
  return "( kids = [\n" + std::string(4 * (i + 1), ' ') + pretty_kids(i + 1, levels) +
         " ],\n" + std::string(4 * i + 2, ' ') + "n = 0 )";
}

}  // namespace

// Cap'n Proto C++ 1.6.1 prettyPrint indents by 2 spaces per level with no
// upper bound. The expected layout matches the 1.6.1 output for 29 levels,
// whose deepest line starts after 112 spaces.
TEST(TextParity, PrettyIndentHasNoClip) {
  struct capn c;
  capn_ptr st;
  ASSERT_EQ(0, decode_text(&Node_dyn, node_chain(29, "(n = 1)").c_str(), &c, &st))
      << err.message;
  char *got = capn_dyn_to_text_pretty(&Node_dyn, st);
  ASSERT_TRUE(got != NULL);
  EXPECT_EQ(pretty_kids(0, 29), std::string(got));
  free(got);
  capn_free(&c);
}

// Cap'n Proto C++ 1.6.1 lexes 0x"..." with kj::parse::doubleQuotedHexBinary:
// a lowercase x, at least 1 byte, and white space only between pairs.
// Each expectation is the d field that C++ 1.6.1 TextCodec decodes, or
// nullptr where it reports a parse error.
TEST(TextParity, HexDataLiteralsNeedOneByte) {
  struct Row {
    const char *in;
    const char *d;
  };
  const Row rows[] = {
      {"0x\"\"", nullptr},          {"0x\" \"", nullptr},
      {"0x\"00\"", "\"\\000\""},    {"0x\"0\"", nullptr},
      {"0x\"0 0\"", nullptr},       {"0x\"AB\"", "\"\\253\""},
      {"0X\"AB\"", nullptr},        {"0x\"\f01\v\"", "\"\\001\""},
      {"0x\"01 \"", "\"\\001\""},   {"0x\" 01\"", "\"\\001\""},
      {"0x\"aB\"", "\"\\253\""},    {"0x\"0 1\"", nullptr},
      {"0x\"01 # c\n02\"", nullptr}, {"0x\"\n\"", nullptr},
      {"0x\"\r01\r\"", "\"\\001\""},
      {"0x\"01 \r\n 02\"", "\"\\001\\002\""},
  };
  for (const Row &r : rows) {
    std::string text = std::string("(d = ") + r.in + ")";
    struct capn c;
    capn_ptr st;
    int rc = decode_text(&Defaults_dyn, text.c_str(), &c, &st);
    if (r.d == nullptr) {
      EXPECT_NE(0, rc) << text;
    } else {
      ASSERT_EQ(0, rc) << text << " " << err.message;
      char *got = capn_dyn_to_text(&Defaults_dyn, st);
      ASSERT_TRUE(got != NULL);
      EXPECT_NE(nullptr, strstr(got, (std::string("d = ") + r.d + ",").c_str())) << got;
      free(got);
    }
    capn_free(&c);
  }

  struct capn c;
  capn_ptr st;
  EXPECT_NE(0, decode_text(&Lists_dyn, "(d = [0x\"\", 0x\"01\"])", &c, &st));
  capn_free(&c);
  EXPECT_NE(0, decode_text(&Lists_dyn, "(d = [0X\"00\"])", &c, &st));
  capn_free(&c);
  ASSERT_EQ(0, decode_text(&Lists_dyn, "(d = [0x\"00\", 0x\"01\"])", &c, &st)) << err.message;
  char *got = capn_dyn_to_text(&Lists_dyn, st);
  ASSERT_TRUE(got != NULL);
  EXPECT_STREQ("(d = [\"\\000\", \"\\001\"])", got);
  free(got);
  capn_free(&c);
}

// A Cap'n Proto C++ 1.6.1 release build decodes null, a bool or a number
// for a $Json.base64 or $Json.hex field as empty data, and rejects an
// array or an object. A Data field without the annotation rejects all of
// them except the byte array. Expectations come from C++ 1.6.1 JsonCodec
// with handleByAnnotation.
TEST(JsonParity, Base64AndHexTakeScalarsAsEmptyData) {
  const char *const values[] = {"null", "true", "false", "5", "-1", "[1,2]", "{}"};
  const char *const fields[] = {"b64", "hx", "raw"};
  for (const char *name : fields) {
    const struct capn_dyn_field *f = need(&Doc_dyn, name);
    ASSERT_NE(nullptr, f);
    for (int i = 0; i < 7; i++) {
      std::string json = std::string("{\"") + name + "\":" + values[i] + "}";
      int raw = strcmp(name, "raw") == 0;
      int empty = !raw && i < 5;
      struct capn c;
      capn_ptr st;
      int rc = decode(&Doc_dyn, json.c_str(), &c, &st);
      if (raw && i == 5) {
        ASSERT_EQ(0, rc) << json << " " << err.message;
        EXPECT_EQ(2, capn_getp(st, (int) f->offset, 1).len) << json;
      } else if (!empty) {
        EXPECT_NE(0, rc) << json;
      } else {
        ASSERT_EQ(0, rc) << json << " " << err.message;
        capn_ptr d = capn_getp(st, (int) f->offset, 1);
        EXPECT_EQ(CAPN_LIST, d.type) << json;
        EXPECT_EQ(0, d.len) << json;
      }
      capn_free(&c);
    }
  }
}

// Cap'n Proto C++ 1.6.1 records each union whose tag it applied in a set
// that refuses a second insert, so a second known tag for the same union
// fails. An unknown tag is not recorded. Accept and reject come from
// C++ 1.6.1 JsonCodec with handleByAnnotation.
TEST(JsonParity, SecondDiscriminatorFails) {
  struct Row {
    const struct capn_dyn_struct *s;
    const char *json;
    int fails;
  };
  const Row rows[] = {
      {&Doc_dyn, "{\"kind\":\"n\",\"n\":4,\"kind\":\"t\"}", 1},
      {&Doc_dyn, "{\"kind\":\"n\",\"kind\":\"n\"}", 1},
      {&Doc_dyn, "{\"kind\":\"n\",\"kind\":\"v\",\"n\":3}", 1},
      {&Doc_dyn, "{\"kind\":\"n\",\"n\":3,\"kind\":\"zzz\"}", 0},
      {&Doc_dyn, "{\"kind\":\"zzz\",\"kind\":\"n\",\"n\":3}", 0},
      {&Doc_dyn, "{\"kind\":\"n\",\"tagged\":\"left\",\"payload\":\"x\"}", 0},
      {&Doc_dyn, "{\"tagged\":\"left\",\"tagged\":\"right_n\",\"payload\":3}", 1},
      {&BoxU_dyn, "{\"kind\":\"left\",\"kind\":\"right\",\"payload\":3}", 1},
      {&BoxU_dyn, "{\"kind\":\"right\",\"payload\":3}", 0},
      {&NamedVal_dyn, "{\"kind\":\"t\",\"payload\":\"a\",\"kind\":\"t\"}", 1},
  };
  for (const Row &r : rows) {
    struct capn c;
    capn_ptr st;
    int rc = decode(r.s, r.json, &c, &st);
    if (r.fails)
      EXPECT_NE(0, rc) << r.json;
    else
      EXPECT_EQ(0, rc) << r.json << " " << err.message;
    capn_free(&c);
  }
}

#ifdef JSON_TEST_THREADS
namespace {

struct SharedReader {
  capn_ptr good;
  capn_ptr bad;
  capn_ptr wrong;
  std::string want;
  std::string want_wrong_json;
  std::string want_wrong_text;
  int failures;
};

struct ThreadArg {
  SharedReader *r;
  int seed;
  int failures;
};

void *json_reader_thread(void *p) {
  ThreadArg *a = static_cast<ThreadArg *>(p);
  for (int i = 0; i < 400; i++) {
    char *got = capn_dyn_to_json(&Node_dyn, (i + a->seed) % 2 ? a->r->bad : a->r->good, 0);
    if ((i + a->seed) % 2) {
      if (got != NULL)
        a->failures++;
    } else if (got == NULL || a->r->want != got) {
      a->failures++;
    }
    free(got);
    free(capn_dyn_to_text(&Node_dyn, (i + a->seed) % 2 ? a->r->bad : a->r->good));
    got = capn_dyn_to_json(&Node_dyn, a->r->wrong, 0);
    if (got == NULL || a->r->want_wrong_json != got)
      a->failures++;
    free(got);
    got = capn_dyn_to_text(&Node_dyn, a->r->wrong);
    if (got == NULL || a->r->want_wrong_text != got)
      a->failures++;
    free(got);

    struct capn own;
    capn_ptr st;
    struct capn_dyn_error e;
    const char *json = "{\"label\":\"t\",\"n\":7}";
    capn_init_malloc(&own);
    if (capn_dyn_from_json(&Node_dyn, json, strlen(json), capn_root(&own).seg, &st, &e) != 0) {
      a->failures++;
    } else {
      char *back = capn_dyn_to_json(&Node_dyn, st, CAPN_DYN_COMPACT);
      if (back == NULL || strcmp(back, json) != 0)
        a->failures++;
      free(back);
    }
    capn_free(&own);
  }
  return NULL;
}

}  // namespace

// capn_dyn_to_json and capn_dyn_to_text may run on several threads over
// one reader, as a
// Cap'n Proto C++ message reader may. A pointer the reader cannot follow
// is classified without writing the session, so the traversal limit and
// the lookup callback stay as the caller set them while other threads read.
// A label that is a struct pointer sets decode_err on every thread, so a
// ThreadSanitizer build reports any plain store to it.
TEST(JsonThreads, OneReaderOnFourThreads) {
  struct capn c;
  capn_ptr root;
  const char *json =
      "{\"kids\":[{\"label\":\"a\",\"n\":1},{\"label\":\"b\",\"n\":2},{\"label\":\"c\",\"n\":3}]}";
  capn_init_malloc(&c);
  ASSERT_EQ(0, capn_dyn_from_json(&Node_dyn, json, strlen(json), capn_root(&c).seg, &root, &err))
      << err.message;
  const struct capn_dyn_field *kids = need(&Node_dyn, "kids");
  capn_ptr list = capn_getp(root, (int) kids->offset, 1);
  ASSERT_EQ(3, list.len);
  SharedReader r;
  r.good = capn_getp(list, 0, 1);
  r.bad = capn_getp(list, 1, 1);
  r.wrong = capn_getp(list, 2, 1);
  const struct capn_dyn_field *label = need(&Node_dyn, "label");
  ASSERT_EQ(0, capn_setp(r.wrong, (int) label->offset, capn_new_struct(r.wrong.seg, 8, 0)));
  r.failures = 0;
  uint64_t word = capn_flip64(((uint64_t) 1 << 22) | 1 | ((uint64_t) 2 << 32) | ((uint64_t) 1 << 35));
  memcpy(r.bad.data + r.bad.datasz, &word, sizeof word);

  const size_t limit = (size_t) 1 << 40;
  c.traversal_limit = limit;
  char *want = capn_dyn_to_json(&Node_dyn, r.good, 0);
  ASSERT_TRUE(want != NULL);
  r.want = want;
  free(want);
  EXPECT_EQ(nullptr, capn_dyn_to_json(&Node_dyn, r.bad, 0));
  c.decode_err = 0;
  char *wrong = capn_dyn_to_json(&Node_dyn, r.wrong, 0);
  ASSERT_TRUE(wrong != NULL);
  EXPECT_EQ(1, c.decode_err);
  r.want_wrong_json = wrong;
  free(wrong);
  c.decode_err = 0;
  wrong = capn_dyn_to_text(&Node_dyn, r.wrong);
  ASSERT_TRUE(wrong != NULL);
  EXPECT_EQ(1, c.decode_err);
  r.want_wrong_text = wrong;
  free(wrong);

  enum { N = 4 };
  pthread_t th[N];
  ThreadArg args[N];
  for (int i = 0; i < N; i++) {
    args[i].r = &r;
    args[i].seed = i;
    args[i].failures = 0;
    ASSERT_EQ(0, pthread_create(&th[i], NULL, json_reader_thread, &args[i]));
  }
  for (int i = 0; i < N; i++) {
    pthread_join(th[i], NULL);
    EXPECT_EQ(0, args[i].failures) << "thread " << i;
  }
  EXPECT_EQ(limit, c.traversal_limit);
  EXPECT_TRUE(c.lookup == NULL);
  capn_free(&c);
}
#endif

// The error contract in capn-dyn.h: on a text pointer outside the message
// the text printers return the document without that field and set
// decode_err, and capn_dyn_to_json returns NULL and sets decode_err.
// Cap'n Proto C++ 1.6.1 TextCodec and JsonCodec throw on this input.
TEST(JsonParity, MalformedPointerContract) {
  struct capn c;
  capn_ptr root;
  ASSERT_EQ(0, decode(&Node_dyn, "{\"label\":\"a\",\"n\":3}", &c, &root)) << err.message;
  const struct capn_dyn_field *label = need(&Node_dyn, "label");
  uint64_t word = capn_flip64(((uint64_t) 1 << 22) | 1 | ((uint64_t) 2 << 32) | ((uint64_t) 1 << 35));
  memcpy(root.data + root.datasz + 8 * label->offset, &word, sizeof word);

  c.decode_err = 0;
  char *text = capn_dyn_to_text(&Node_dyn, root);
  ASSERT_TRUE(text != NULL);
  EXPECT_STREQ("(n = 3)", text);
  EXPECT_EQ(1, c.decode_err);
  free(text);

  c.decode_err = 0;
  char *pretty = capn_dyn_to_text_pretty(&Node_dyn, root);
  ASSERT_TRUE(pretty != NULL);
  EXPECT_EQ(1, c.decode_err);
  free(pretty);

  c.decode_err = 0;
  EXPECT_EQ(nullptr, capn_dyn_to_json(&Node_dyn, root, 0));
  EXPECT_EQ(1, c.decode_err);
  capn_free(&c);
}

// capn_dyn_set_bits stores the bits it is given. Cap'n Proto C++ 1.6.1
// DynamicStruct::Builder::set passes a Float32 through double, which sets
// the quiet bit: 0x7f800001 is stored as 0x7fc00001 and 0x7fbfffff as
// 0x7fffffff.
TEST(JsonParity, SetBitsKeepsFloat32SignalingNan) {
  struct capn c;
  capn_ptr st;
  const struct capn_dyn_field *f32 = need(&Defaults_dyn, "f32");
  for (uint64_t bits : {0x7f800001ull, 0x7fbfffffull}) {
    ASSERT_EQ(0, decode(&Defaults_dyn, "{}", &c, &st)) << err.message;
    ASSERT_EQ(0, capn_dyn_set_bits(st, f32, bits));
    EXPECT_EQ(bits, capn_dyn_get_bits(st, f32));
    capn_free(&c);
  }
}

// A quoted JSON integer is read as kj parseAs<int64_t> or parseAs<uint64_t>
// reads it: strtoll or strtoull over the whole string, so leading white
// space and a plus sign are accepted and trailing bytes are not. Each row
// is the field value from Cap'n Proto C++ 1.6.1 JsonCodec, or nullptr where
// it reports an error.
TEST(JsonParity, QuotedIntegersParseLikeStrtoll) {
  struct Row {
    const char *field;
    const char *json;
    const char *want;
  };
  const Row rows[] = {
      {"i8", "{\"i8\":\" 5\"}", "5"},
      {"i8", "{\"i8\":\"  5\"}", "5"},
      {"i8", "{\"i8\":\"\\t5\"}", "5"},
      {"i8", "{\"i8\":\"\\n5\"}", "5"},
      {"i8", "{\"i8\":\"5 \"}", nullptr},
      {"i8", "{\"i8\":\"+5\"}", "5"},
      {"i8", "{\"i8\":\" +5\"}", "5"},
      {"i8", "{\"i8\":\" -5\"}", "-5"},
      {"i8", "{\"i8\":\"-5\"}", "-5"},
      {"i8", "{\"i8\":\"-0\"}", "0"},
      {"i8", "{\"i8\":\"+0\"}", "0"},
      {"i8", "{\"i8\":\"0x10\"}", "16"},
      {"i8", "{\"i8\":\" 0x10\"}", nullptr},
      {"i8", "{\"i8\":\"-0x10\"}", "-16"},
      {"i8", "{\"i8\":\"0X1f\"}", "31"},
      {"i8", "{\"i8\":\"+0x10\"}", nullptr},
      {"i8", "{\"i8\":\"0x\"}", nullptr},
      {"i8", "{\"i8\":\"\"}", nullptr},
      {"i8", "{\"i8\":\" \"}", nullptr},
      {"i8", "{\"i8\":\"08\"}", "8"},
      {"i8", "{\"i8\":\"010\"}", "10"},
      {"i8", "{\"i8\":\"1e2\"}", nullptr},
      {"i8", "{\"i8\":\"5.0\"}", nullptr},
      {"i8", "{\"i8\":\"-9223372036854775808\"}", nullptr},
      {"i8", "{\"i8\":\"9223372036854775807\"}", nullptr},
      {"i8", "{\"i8\":\"9223372036854775808\"}", nullptr},
      {"i8", "{\"i8\":\"18446744073709551615\"}", nullptr},
      {"i8", "{\"i8\":\"18446744073709551616\"}", nullptr},
      {"i8", "{\"i8\":\" -1\"}", "-1"},
      {"i8", "{\"i8\":\"-18446744073709551615\"}", nullptr},
      {"i8", "{\"i8\":\"4294967295\"}", nullptr},
      {"i8", "{\"i8\":\"4294967296\"}", nullptr},
      {"i8", "{\"i8\":\"-2147483648\"}", nullptr},
      {"i8", "{\"i8\":\"-2147483649\"}", nullptr},
      {"i8", "{\"i8\":\"255\"}", nullptr},
      {"i8", "{\"i8\":\"256\"}", nullptr},
      {"i8", "{\"i8\":\"-128\"}", "-128"},
      {"i8", "{\"i8\":\"-129\"}", nullptr},
      {"i8", "{\"i8\":\"0xffffffffffffffff\"}", nullptr},
      {"i8", "{\"i8\":\"-0x8000000000000000\"}", nullptr},
      {"i8", "{\"i8\":\"00x5\"}", nullptr},
      {"i8", "{\"i8\":\"\\u000b5\"}", "5"},
      {"i8", "{\"i8\":\"\\f5\"}", "5"},
      {"i8", "{\"i8\":\"\\r5\"}", "5"},
      {"i8", "{\"i8\":\"\\u00005\"}", nullptr},
      {"i8", "{\"i8\":\"5\\u0000\"}", nullptr},
      {"i32", "{\"i32\":\" 5\"}", "5"},
      {"i32", "{\"i32\":\"  5\"}", "5"},
      {"i32", "{\"i32\":\"\\t5\"}", "5"},
      {"i32", "{\"i32\":\"\\n5\"}", "5"},
      {"i32", "{\"i32\":\"5 \"}", nullptr},
      {"i32", "{\"i32\":\"+5\"}", "5"},
      {"i32", "{\"i32\":\" +5\"}", "5"},
      {"i32", "{\"i32\":\" -5\"}", "-5"},
      {"i32", "{\"i32\":\"-5\"}", "-5"},
      {"i32", "{\"i32\":\"-0\"}", "0"},
      {"i32", "{\"i32\":\"+0\"}", "0"},
      {"i32", "{\"i32\":\"0x10\"}", "16"},
      {"i32", "{\"i32\":\" 0x10\"}", nullptr},
      {"i32", "{\"i32\":\"-0x10\"}", "-16"},
      {"i32", "{\"i32\":\"0X1f\"}", "31"},
      {"i32", "{\"i32\":\"+0x10\"}", nullptr},
      {"i32", "{\"i32\":\"0x\"}", nullptr},
      {"i32", "{\"i32\":\"\"}", nullptr},
      {"i32", "{\"i32\":\" \"}", nullptr},
      {"i32", "{\"i32\":\"08\"}", "8"},
      {"i32", "{\"i32\":\"010\"}", "10"},
      {"i32", "{\"i32\":\"1e2\"}", nullptr},
      {"i32", "{\"i32\":\"5.0\"}", nullptr},
      {"i32", "{\"i32\":\"-9223372036854775808\"}", nullptr},
      {"i32", "{\"i32\":\"9223372036854775807\"}", nullptr},
      {"i32", "{\"i32\":\"9223372036854775808\"}", nullptr},
      {"i32", "{\"i32\":\"18446744073709551615\"}", nullptr},
      {"i32", "{\"i32\":\"18446744073709551616\"}", nullptr},
      {"i32", "{\"i32\":\" -1\"}", "-1"},
      {"i32", "{\"i32\":\"-18446744073709551615\"}", nullptr},
      {"i32", "{\"i32\":\"4294967295\"}", nullptr},
      {"i32", "{\"i32\":\"4294967296\"}", nullptr},
      {"i32", "{\"i32\":\"-2147483648\"}", "-2147483648"},
      {"i32", "{\"i32\":\"-2147483649\"}", nullptr},
      {"i32", "{\"i32\":\"255\"}", "255"},
      {"i32", "{\"i32\":\"256\"}", "256"},
      {"i32", "{\"i32\":\"-128\"}", "-128"},
      {"i32", "{\"i32\":\"-129\"}", "-129"},
      {"i32", "{\"i32\":\"0xffffffffffffffff\"}", nullptr},
      {"i32", "{\"i32\":\"-0x8000000000000000\"}", nullptr},
      {"i32", "{\"i32\":\"00x5\"}", nullptr},
      {"i32", "{\"i32\":\"\\u000b5\"}", "5"},
      {"i32", "{\"i32\":\"\\f5\"}", "5"},
      {"i32", "{\"i32\":\"\\r5\"}", "5"},
      {"i32", "{\"i32\":\"\\u00005\"}", nullptr},
      {"i32", "{\"i32\":\"5\\u0000\"}", nullptr},
      {"i64", "{\"i64\":\" 5\"}", "5"},
      {"i64", "{\"i64\":\"  5\"}", "5"},
      {"i64", "{\"i64\":\"\\t5\"}", "5"},
      {"i64", "{\"i64\":\"\\n5\"}", "5"},
      {"i64", "{\"i64\":\"5 \"}", nullptr},
      {"i64", "{\"i64\":\"+5\"}", "5"},
      {"i64", "{\"i64\":\" +5\"}", "5"},
      {"i64", "{\"i64\":\" -5\"}", "-5"},
      {"i64", "{\"i64\":\"-5\"}", "-5"},
      {"i64", "{\"i64\":\"-0\"}", "0"},
      {"i64", "{\"i64\":\"+0\"}", "0"},
      {"i64", "{\"i64\":\"0x10\"}", "16"},
      {"i64", "{\"i64\":\" 0x10\"}", nullptr},
      {"i64", "{\"i64\":\"-0x10\"}", "-16"},
      {"i64", "{\"i64\":\"0X1f\"}", "31"},
      {"i64", "{\"i64\":\"+0x10\"}", nullptr},
      {"i64", "{\"i64\":\"0x\"}", nullptr},
      {"i64", "{\"i64\":\"\"}", nullptr},
      {"i64", "{\"i64\":\" \"}", nullptr},
      {"i64", "{\"i64\":\"08\"}", "8"},
      {"i64", "{\"i64\":\"010\"}", "10"},
      {"i64", "{\"i64\":\"1e2\"}", nullptr},
      {"i64", "{\"i64\":\"5.0\"}", nullptr},
      {"i64", "{\"i64\":\"-9223372036854775808\"}", "-9223372036854775808"},
      {"i64", "{\"i64\":\"9223372036854775807\"}", "9223372036854775807"},
      {"i64", "{\"i64\":\"9223372036854775808\"}", nullptr},
      {"i64", "{\"i64\":\"18446744073709551615\"}", nullptr},
      {"i64", "{\"i64\":\"18446744073709551616\"}", nullptr},
      {"i64", "{\"i64\":\" -1\"}", "-1"},
      {"i64", "{\"i64\":\"-18446744073709551615\"}", nullptr},
      {"i64", "{\"i64\":\"4294967295\"}", "4294967295"},
      {"i64", "{\"i64\":\"4294967296\"}", "4294967296"},
      {"i64", "{\"i64\":\"-2147483648\"}", "-2147483648"},
      {"i64", "{\"i64\":\"-2147483649\"}", "-2147483649"},
      {"i64", "{\"i64\":\"255\"}", "255"},
      {"i64", "{\"i64\":\"256\"}", "256"},
      {"i64", "{\"i64\":\"-128\"}", "-128"},
      {"i64", "{\"i64\":\"-129\"}", "-129"},
      {"i64", "{\"i64\":\"0xffffffffffffffff\"}", nullptr},
      {"i64", "{\"i64\":\"-0x8000000000000000\"}", "-9223372036854775808"},
      {"i64", "{\"i64\":\"00x5\"}", nullptr},
      {"i64", "{\"i64\":\"\\u000b5\"}", "5"},
      {"i64", "{\"i64\":\"\\f5\"}", "5"},
      {"i64", "{\"i64\":\"\\r5\"}", "5"},
      {"i64", "{\"i64\":\"\\u00005\"}", nullptr},
      {"i64", "{\"i64\":\"5\\u0000\"}", nullptr},
      {"u8", "{\"u8\":\" 5\"}", "5"},
      {"u8", "{\"u8\":\"  5\"}", "5"},
      {"u8", "{\"u8\":\"\\t5\"}", "5"},
      {"u8", "{\"u8\":\"\\n5\"}", "5"},
      {"u8", "{\"u8\":\"5 \"}", nullptr},
      {"u8", "{\"u8\":\"+5\"}", "5"},
      {"u8", "{\"u8\":\" +5\"}", "5"},
      {"u8", "{\"u8\":\" -5\"}", nullptr},
      {"u8", "{\"u8\":\"-5\"}", nullptr},
      {"u8", "{\"u8\":\"-0\"}", nullptr},
      {"u8", "{\"u8\":\"+0\"}", "0"},
      {"u8", "{\"u8\":\"0x10\"}", "16"},
      {"u8", "{\"u8\":\" 0x10\"}", nullptr},
      {"u8", "{\"u8\":\"-0x10\"}", nullptr},
      {"u8", "{\"u8\":\"0X1f\"}", "31"},
      {"u8", "{\"u8\":\"+0x10\"}", nullptr},
      {"u8", "{\"u8\":\"0x\"}", nullptr},
      {"u8", "{\"u8\":\"\"}", nullptr},
      {"u8", "{\"u8\":\" \"}", nullptr},
      {"u8", "{\"u8\":\"08\"}", "8"},
      {"u8", "{\"u8\":\"010\"}", "10"},
      {"u8", "{\"u8\":\"1e2\"}", nullptr},
      {"u8", "{\"u8\":\"5.0\"}", nullptr},
      {"u8", "{\"u8\":\"-9223372036854775808\"}", nullptr},
      {"u8", "{\"u8\":\"9223372036854775807\"}", nullptr},
      {"u8", "{\"u8\":\"9223372036854775808\"}", nullptr},
      {"u8", "{\"u8\":\"18446744073709551615\"}", nullptr},
      {"u8", "{\"u8\":\"18446744073709551616\"}", nullptr},
      {"u8", "{\"u8\":\" -1\"}", nullptr},
      {"u8", "{\"u8\":\"-18446744073709551615\"}", nullptr},
      {"u8", "{\"u8\":\"4294967295\"}", nullptr},
      {"u8", "{\"u8\":\"4294967296\"}", nullptr},
      {"u8", "{\"u8\":\"-2147483648\"}", nullptr},
      {"u8", "{\"u8\":\"-2147483649\"}", nullptr},
      {"u8", "{\"u8\":\"255\"}", "255"},
      {"u8", "{\"u8\":\"256\"}", nullptr},
      {"u8", "{\"u8\":\"-128\"}", nullptr},
      {"u8", "{\"u8\":\"-129\"}", nullptr},
      {"u8", "{\"u8\":\"0xffffffffffffffff\"}", nullptr},
      {"u8", "{\"u8\":\"-0x8000000000000000\"}", nullptr},
      {"u8", "{\"u8\":\"00x5\"}", nullptr},
      {"u8", "{\"u8\":\"\\u000b5\"}", "5"},
      {"u8", "{\"u8\":\"\\f5\"}", "5"},
      {"u8", "{\"u8\":\"\\r5\"}", "5"},
      {"u8", "{\"u8\":\"\\u00005\"}", nullptr},
      {"u8", "{\"u8\":\"5\\u0000\"}", nullptr},
      {"u32", "{\"u32\":\" 5\"}", "5"},
      {"u32", "{\"u32\":\"  5\"}", "5"},
      {"u32", "{\"u32\":\"\\t5\"}", "5"},
      {"u32", "{\"u32\":\"\\n5\"}", "5"},
      {"u32", "{\"u32\":\"5 \"}", nullptr},
      {"u32", "{\"u32\":\"+5\"}", "5"},
      {"u32", "{\"u32\":\" +5\"}", "5"},
      {"u32", "{\"u32\":\" -5\"}", nullptr},
      {"u32", "{\"u32\":\"-5\"}", nullptr},
      {"u32", "{\"u32\":\"-0\"}", nullptr},
      {"u32", "{\"u32\":\"+0\"}", "0"},
      {"u32", "{\"u32\":\"0x10\"}", "16"},
      {"u32", "{\"u32\":\" 0x10\"}", nullptr},
      {"u32", "{\"u32\":\"-0x10\"}", nullptr},
      {"u32", "{\"u32\":\"0X1f\"}", "31"},
      {"u32", "{\"u32\":\"+0x10\"}", nullptr},
      {"u32", "{\"u32\":\"0x\"}", nullptr},
      {"u32", "{\"u32\":\"\"}", nullptr},
      {"u32", "{\"u32\":\" \"}", nullptr},
      {"u32", "{\"u32\":\"08\"}", "8"},
      {"u32", "{\"u32\":\"010\"}", "10"},
      {"u32", "{\"u32\":\"1e2\"}", nullptr},
      {"u32", "{\"u32\":\"5.0\"}", nullptr},
      {"u32", "{\"u32\":\"-9223372036854775808\"}", nullptr},
      {"u32", "{\"u32\":\"9223372036854775807\"}", nullptr},
      {"u32", "{\"u32\":\"9223372036854775808\"}", nullptr},
      {"u32", "{\"u32\":\"18446744073709551615\"}", nullptr},
      {"u32", "{\"u32\":\"18446744073709551616\"}", nullptr},
      {"u32", "{\"u32\":\" -1\"}", nullptr},
      {"u32", "{\"u32\":\"-18446744073709551615\"}", nullptr},
      {"u32", "{\"u32\":\"4294967295\"}", "4294967295"},
      {"u32", "{\"u32\":\"4294967296\"}", nullptr},
      {"u32", "{\"u32\":\"-2147483648\"}", nullptr},
      {"u32", "{\"u32\":\"-2147483649\"}", nullptr},
      {"u32", "{\"u32\":\"255\"}", "255"},
      {"u32", "{\"u32\":\"256\"}", "256"},
      {"u32", "{\"u32\":\"-128\"}", nullptr},
      {"u32", "{\"u32\":\"-129\"}", nullptr},
      {"u32", "{\"u32\":\"0xffffffffffffffff\"}", nullptr},
      {"u32", "{\"u32\":\"-0x8000000000000000\"}", nullptr},
      {"u32", "{\"u32\":\"00x5\"}", nullptr},
      {"u32", "{\"u32\":\"\\u000b5\"}", "5"},
      {"u32", "{\"u32\":\"\\f5\"}", "5"},
      {"u32", "{\"u32\":\"\\r5\"}", "5"},
      {"u32", "{\"u32\":\"\\u00005\"}", nullptr},
      {"u32", "{\"u32\":\"5\\u0000\"}", nullptr},
      {"u64", "{\"u64\":\" 5\"}", "5"},
      {"u64", "{\"u64\":\"  5\"}", "5"},
      {"u64", "{\"u64\":\"\\t5\"}", "5"},
      {"u64", "{\"u64\":\"\\n5\"}", "5"},
      {"u64", "{\"u64\":\"5 \"}", nullptr},
      {"u64", "{\"u64\":\"+5\"}", "5"},
      {"u64", "{\"u64\":\" +5\"}", "5"},
      {"u64", "{\"u64\":\" -5\"}", "18446744073709551611"},
      {"u64", "{\"u64\":\"-5\"}", nullptr},
      {"u64", "{\"u64\":\"-0\"}", nullptr},
      {"u64", "{\"u64\":\"+0\"}", "0"},
      {"u64", "{\"u64\":\"0x10\"}", "16"},
      {"u64", "{\"u64\":\" 0x10\"}", nullptr},
      {"u64", "{\"u64\":\"-0x10\"}", nullptr},
      {"u64", "{\"u64\":\"0X1f\"}", "31"},
      {"u64", "{\"u64\":\"+0x10\"}", nullptr},
      {"u64", "{\"u64\":\"0x\"}", nullptr},
      {"u64", "{\"u64\":\"\"}", nullptr},
      {"u64", "{\"u64\":\" \"}", nullptr},
      {"u64", "{\"u64\":\"08\"}", "8"},
      {"u64", "{\"u64\":\"010\"}", "10"},
      {"u64", "{\"u64\":\"1e2\"}", nullptr},
      {"u64", "{\"u64\":\"5.0\"}", nullptr},
      {"u64", "{\"u64\":\"-9223372036854775808\"}", nullptr},
      {"u64", "{\"u64\":\"9223372036854775807\"}", "9223372036854775807"},
      {"u64", "{\"u64\":\"9223372036854775808\"}", "9223372036854775808"},
      {"u64", "{\"u64\":\"18446744073709551615\"}", "18446744073709551615"},
      {"u64", "{\"u64\":\"18446744073709551616\"}", nullptr},
      {"u64", "{\"u64\":\" -1\"}", "18446744073709551615"},
      {"u64", "{\"u64\":\"-18446744073709551615\"}", nullptr},
      {"u64", "{\"u64\":\"4294967295\"}", "4294967295"},
      {"u64", "{\"u64\":\"4294967296\"}", "4294967296"},
      {"u64", "{\"u64\":\"-2147483648\"}", nullptr},
      {"u64", "{\"u64\":\"-2147483649\"}", nullptr},
      {"u64", "{\"u64\":\"255\"}", "255"},
      {"u64", "{\"u64\":\"256\"}", "256"},
      {"u64", "{\"u64\":\"-128\"}", nullptr},
      {"u64", "{\"u64\":\"-129\"}", nullptr},
      {"u64", "{\"u64\":\"0xffffffffffffffff\"}", "18446744073709551615"},
      {"u64", "{\"u64\":\"-0x8000000000000000\"}", nullptr},
      {"u64", "{\"u64\":\"00x5\"}", nullptr},
      {"u64", "{\"u64\":\"\\u000b5\"}", "5"},
      {"u64", "{\"u64\":\"\\f5\"}", "5"},
      {"u64", "{\"u64\":\"\\r5\"}", "5"},
      {"u64", "{\"u64\":\"\\u00005\"}", nullptr},
      {"u64", "{\"u64\":\"5\\u0000\"}", nullptr},
  };
  for (const Row &r : rows) {
    const struct capn_dyn_field *f = need(&Defaults_dyn, r.field);
    ASSERT_NE(nullptr, f);
    struct capn c;
    capn_ptr st;
    int rc = decode(&Defaults_dyn, r.json, &c, &st);
    if (r.want == nullptr) {
      EXPECT_NE(0, rc) << r.json;
    } else {
      ASSERT_EQ(0, rc) << r.json << " " << err.message;
      uint64_t bits = capn_dyn_get_bits(st, f);
      std::string got;
      if (r.field[0] == 'i')
        got = std::to_string(capn_dyn_bits_to_i64(f, bits));
      else
        got = std::to_string(bits);
      EXPECT_EQ(std::string(r.want), got) << r.json;
    }
    capn_free(&c);
  }
}

// Cap'n Proto C++ 1.6.1 stringify prints a set AnyPointer, AnyStruct,
// AnyList or Capability field as <opaque pointer> and reads no target.
// Its has() follows far landing pads, so a far pointer whose pad is out of
// bounds fails. The C text leaves that field out and sets decode_err.
// JsonCodec has no encoding for these fields, so every set one fails and
// capn_dyn_to_json returns NULL with decode_err set.
TEST(JsonParity, AnyPointerFieldsAreOpaque) {
  struct Row {
    const char *seg;
    const char *text;
    int text_err;
    const char *json;
  };
  // Root pointer, tag word, then the words of p, s, l and c.
  const Row rows[] = {
      {"0000000001000400" "0500000000000000" "0000000000000000"
       "0000000000000000" "0000000000000000" "0000000000000000",
       "(tag = 5)", 0, "{\"tag\":5}"},
      {"0000000001000400" "0500000000000000" "0c00000001000000"
       "0000000000000000" "0000000000000000" "0000000000000000"
       "ffffffffffffffff",
       "(p = <opaque pointer>, tag = 5)", 0, nullptr},
      {"0000000001000400" "0500000000000000" "0010000001000000"
       "0000000000000000" "0000000000000000" "0000000000000000",
       "(p = <opaque pointer>, tag = 5)", 0, nullptr},
      {"0000000001000400" "0500000000000000" "0000000000000000"
       "0000000000000000" "0110000005000000" "0000000000000000",
       "(l = <opaque pointer>, tag = 5)", 0, nullptr},
      {"0000000001000400" "0500000000000000" "0000000000000000"
       "0000000000000000" "0000000000000000" "0300000000000000",
       "(c = <opaque pointer>, tag = 5)", 0, nullptr},
      {"0000000001000400" "0500000000000000" "0210000000000000"
       "0000000000000000" "0000000000000000" "0000000000000000",
       "(tag = 5)", 1, nullptr},
  };
  for (const Row &r : rows) {
    std::string hex = r.seg;
    std::string bytes(8, '\0');
    bytes[4] = (char) (hex.size() / 16);
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
      bytes.push_back((char) std::stoi(hex.substr(i, 2), nullptr, 16));
    struct capn c;
    ASSERT_EQ(0, capn_init_mem(&c, (const uint8_t *) bytes.data(), bytes.size(), 0)) << r.seg;
    capn_ptr root = capn_getp(capn_root(&c), 0, 1);
    c.decode_err = 0;
    char *text = capn_dyn_to_text(&Any_dyn, root);
    ASSERT_TRUE(text != NULL) << r.seg;
    EXPECT_STREQ(r.text, text) << r.seg;
    EXPECT_EQ(r.text_err, c.decode_err) << r.seg;
    free(text);
    for (int flags : {CAPN_DYN_COMPACT, CAPN_DYN_COMPACT | CAPN_DYN_PLAIN}) {
      c.decode_err = 0;
      char *json = capn_dyn_to_json(&Any_dyn, root, flags);
      if (r.json == nullptr) {
        EXPECT_EQ(nullptr, json) << r.seg << " " << flags;
        EXPECT_EQ(1, c.decode_err) << r.seg << " " << flags;
      } else {
        ASSERT_TRUE(json != NULL) << r.seg << " " << flags;
        EXPECT_STREQ(r.json, json) << r.seg << " " << flags;
        EXPECT_EQ(0, c.decode_err) << r.seg << " " << flags;
      }
      free(json);
    }
    capn_free(&c);
  }
}

// Cap'n Proto C++ 1.6.1 JsonCodec keeps the raw bytes 0x01 to 0x1f and 0x7f
// in a string. Only the quote, the backslash and the zero byte stop it.
// Each row is the text and compact JSON value C++ 1.6.1 prints after that
// decode. A raw zero byte ends the input, so the string never closes.
TEST(JsonParity, RawControlBytesInStrings) {
  struct Row {
    unsigned char byte;
    const char *text;
    const char *json;
  };
  const Row rows[] = {
      {0x01, "\"a\\001b\"", "\"a\\u0001b\""},
      {0x02, "\"a\\002b\"", "\"a\\u0002b\""},
      {0x03, "\"a\\003b\"", "\"a\\u0003b\""},
      {0x04, "\"a\\004b\"", "\"a\\u0004b\""},
      {0x05, "\"a\\005b\"", "\"a\\u0005b\""},
      {0x06, "\"a\\006b\"", "\"a\\u0006b\""},
      {0x07, "\"a\\ab\"", "\"a\\u0007b\""},
      {0x08, "\"a\\bb\"", "\"a\\bb\""},
      {0x09, "\"a\\tb\"", "\"a\\tb\""},
      {0x0a, "\"a\\nb\"", "\"a\\nb\""},
      {0x0b, "\"a\\vb\"", "\"a\\u000bb\""},
      {0x0c, "\"a\\fb\"", "\"a\\fb\""},
      {0x0d, "\"a\\rb\"", "\"a\\rb\""},
      {0x0e, "\"a\\016b\"", "\"a\\u000eb\""},
      {0x0f, "\"a\\017b\"", "\"a\\u000fb\""},
      {0x10, "\"a\\020b\"", "\"a\\u0010b\""},
      {0x11, "\"a\\021b\"", "\"a\\u0011b\""},
      {0x12, "\"a\\022b\"", "\"a\\u0012b\""},
      {0x13, "\"a\\023b\"", "\"a\\u0013b\""},
      {0x14, "\"a\\024b\"", "\"a\\u0014b\""},
      {0x15, "\"a\\025b\"", "\"a\\u0015b\""},
      {0x16, "\"a\\026b\"", "\"a\\u0016b\""},
      {0x17, "\"a\\027b\"", "\"a\\u0017b\""},
      {0x18, "\"a\\030b\"", "\"a\\u0018b\""},
      {0x19, "\"a\\031b\"", "\"a\\u0019b\""},
      {0x1a, "\"a\\032b\"", "\"a\\u001ab\""},
      {0x1b, "\"a\\033b\"", "\"a\\u001bb\""},
      {0x1c, "\"a\\034b\"", "\"a\\u001cb\""},
      {0x1d, "\"a\\035b\"", "\"a\\u001db\""},
      {0x1e, "\"a\\036b\"", "\"a\\u001eb\""},
      {0x1f, "\"a\\037b\"", "\"a\\u001fb\""},
      {0x7f, "\"a\\177b\"", "\"a\x7f" "b\""},
  };
  for (const Row &r : rows) {
    std::string doc = std::string("{\"t\":\"a") + (char) r.byte + "b\"}";
    struct capn c;
    capn_ptr root;
    clear_err();
    capn_init_malloc(&c);
    ASSERT_EQ(0, capn_dyn_from_json(&Defaults_dyn, doc.data(), doc.size(), capn_root(&c).seg,
                                    &root, &err))
        << (int) r.byte << " " << err.message;
    const struct capn_dyn_field *t = need(&Defaults_dyn, "t");
    capn_text tx = capn_get_text(root, (int) t->offset, (capn_text){0, NULL, NULL});
    EXPECT_EQ(std::string("a") + (char) r.byte + "b", std::string(tx.str, tx.len)) << (int) r.byte;
    char *text = capn_dyn_to_text(&Defaults_dyn, root);
    ASSERT_TRUE(text != NULL);
    EXPECT_NE(nullptr, strstr(text, (std::string("t = ") + r.text).c_str())) << (int) r.byte << text;
    free(text);
    char *json = capn_dyn_to_json(&Defaults_dyn, root, CAPN_DYN_COMPACT);
    ASSERT_TRUE(json != NULL);
    EXPECT_NE(nullptr, strstr(json, (std::string("\"t\":") + r.json).c_str())) << (int) r.byte << json;
    free(json);
    capn_free(&c);
  }
  std::string nul("{\"t\":\"a\0b\"}", 10);
  struct capn c;
  capn_ptr root;
  clear_err();
  capn_init_malloc(&c);
  EXPECT_EQ(-1, capn_dyn_from_json(&Defaults_dyn, nul.data(), nul.size(), capn_root(&c).seg,
                                   &root, &err));
  capn_free(&c);
}

// Cap'n Proto C++ 1.6.1 JsonCodec reads a zero byte as the end of the input.
// Bytes after a zero that follows a whole value are not read.
// A zero inside the value leaves it unfinished and the decode fails.
TEST(JsonParity, ZeroByteEndsInput) {
  struct Row {
    std::string doc;
    bool ok;
  };
  const Row rows[] = {
      {std::string("{\"i8\":1}\0", 9), true},
      {std::string("{\"t\":\"ab\"}\0garbage", 18), true},
      {std::string("{\"i8\":1\0}", 9), false},
      {std::string("\0", 1), false},
      {std::string("{\"i8\":1, \0 \"i16\":2}", 20), false},
  };
  const struct capn_dyn_field *t = need(&Defaults_dyn, "t");
  for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
    struct capn c;
    capn_ptr root;
    clear_err();
    capn_init_malloc(&c);
    int rc = capn_dyn_from_json(&Defaults_dyn, rows[i].doc.data(), rows[i].doc.size(),
                                capn_root(&c).seg, &root, &err);
    EXPECT_EQ(rows[i].ok ? 0 : -1, rc) << i << " " << err.message;
    if (rc == 0 && i == 0) {
      char *text = capn_dyn_to_text(&Defaults_dyn, root);
      ASSERT_TRUE(text != NULL);
      EXPECT_NE(nullptr, strstr(text, "i8 = 1,")) << text;
      free(text);
    }
    if (rc == 0 && i == 1) {
      capn_text tx = capn_get_text(root, (int) t->offset, (capn_text){0, NULL, NULL});
      EXPECT_EQ("ab", std::string(tx.str, tx.len));
    }
    capn_free(&c);
  }
}

// A struct in a standalone segment has no session to take decode_err.
// A bad far pointer or a bad other pointer in an AnyPointer field prints
// as it does from a message reader, and nothing writes through the
// missing session.
TEST(JsonParity, AnyPointerFieldsInAStandaloneSegment) {
  const uint64_t bad[] = {0x0000000000001002ull, 0x000000000000001full,
                          0x0000006300000002ull};
  for (uint64_t w : bad) {
    uint64_t words[6] = {5, w, 0, 0, 0, 0};
    std::string framed(8, '\0');
    framed[4] = 7;
    for (int i = 0; i < 8; i++)
      framed.push_back((char) (0x0004000100000000ull >> (8 * i) & 0xff));
    for (uint64_t x : words)
      for (int i = 0; i < 8; i++)
        framed.push_back((char) (x >> (8 * i) & 0xff));
    struct capn c;
    ASSERT_EQ(0, capn_init_mem(&c, (const uint8_t *) framed.data(), framed.size(), 0));
    capn_ptr root = capn_getp(capn_root(&c), 0, 1);
    char *want_text = capn_dyn_to_text(&Any_dyn, root);
    char *want_json = capn_dyn_to_json(&Any_dyn, root, CAPN_DYN_COMPACT);

    /* The segment holds the same little-endian bytes as the frame. */
    alignas(8) char le[sizeof words];
    memcpy(le, framed.data() + 16, sizeof le);
    struct capn_segment seg;
    memset(&seg, 0, sizeof seg);
    seg.data = le;
    seg.len = seg.cap = sizeof le;
    capn_ptr st;
    memset(&st, 0, sizeof st);
    st.type = CAPN_STRUCT;
    st.seg = &seg;
    st.data = seg.data;
    st.datasz = 8;
    st.ptrs = 4;
    char *text = capn_dyn_to_text(&Any_dyn, st);
    char *pretty = capn_dyn_to_text_pretty(&Any_dyn, st);
    char *json = capn_dyn_to_json(&Any_dyn, st, CAPN_DYN_COMPACT);
    ASSERT_TRUE(want_text != NULL) << std::hex << w;
    ASSERT_TRUE(text != NULL) << std::hex << w;
    EXPECT_STREQ(want_text, text) << std::hex << w;
    EXPECT_TRUE(pretty != NULL) << std::hex << w;
    EXPECT_EQ(want_json == NULL, json == NULL) << std::hex << w;
    free(want_text);
    free(want_json);
    free(text);
    free(pretty);
    free(json);
    capn_free(&c);
  }
}
