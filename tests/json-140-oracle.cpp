/* Prints canonical bytes from Cap'n Proto 1.6.1 JsonCodec. 1.4.0 prints the same bytes.
 *
 *   capnp compile -oc++:. -I"$PREFIX/include" json-140-oracle.capnp
 *   c++ -std=c++14 -I. -I"$PREFIX/include" json-140-oracle.cpp \
 *       json-140-oracle.capnp.c++ -L"$PREFIX/lib" -lcapnp-json -lcapnp -lkj -pthread
 *
 * Call handleByAnnotation before decode. Without it, 1.6.1 ignores
 * $Json.name, $Json.flatten, and $Json.discriminator.
 */
#include "json-140-oracle.capnp.h"
#include <capnp/compat/json.h>
#include <capnp/message.h>
#include <iostream>
#include <iomanip>
#include <string.h>

static void hexout(kj::ArrayPtr<const capnp::word> words) {
  auto bytes = kj::arrayPtr(reinterpret_cast<const unsigned char *>(words.begin()),
                            words.size() * sizeof(capnp::word));
  for (auto b : bytes)
    std::cout << std::hex << std::setw(2) << std::setfill('0') << (int)b;
}

template <typename T>
static void one(const char *label, const char *json) {
  capnp::MallocMessageBuilder mb;
  auto root = mb.initRoot<T>();
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation<T>();
    codec.decode(kj::ArrayPtr<const char>(json, strlen(json)), root);
    auto words = capnp::canonicalize(root.asReader());
    std::cout << "OK " << label << " hex=";
    hexout(words);
    std::cout << "\n";
  } catch (const kj::Exception &e) {
    std::cout << "ERR " << label << " " << e.getDescription().cStr() << "\n";
  }
}

int main() {
  one<Doc>("verde", "{\"hue\":\"verde\"}");
  one<Doc>("green", "{\"hue\":\"green\"}");
  one<Doc>("red", "{\"hue\":\"red\"}");
  one<Doc>("blue", "{\"hue\":\"blue\"}");
  one<Doc>("hue1", "{\"hue\":1}");
  one<Doc>("tag-then-n", "{\"kind\":\"n\",\"n\":1}");
  one<Doc>("n-then-tag", "{\"n\":1,\"kind\":\"n\"}");
  one<Doc>("missing", "{\"kind\":\"missing\"}");
  one<Doc>("kind-num", "{\"kind\":1}");
  one<Doc>("n-then-missing", "{\"n\":1,\"kind\":\"missing\"}");
  one<Doc>("tagged-then-payload", "{\"tagged\":\"left\",\"payload\":\"zz\"}");
  one<Doc>("payload-then-tagged", "{\"payload\":\"zz\",\"tagged\":\"left\"}");
  one<ArmBox>("arm-value", "{\"value\":\"zz\"}");
  one<ArmBox>("arm-foo-then-type", "{\"foo\":3,\"type\":\"foo\"}");
  one<ArmBox>("arm-type-then-foo", "{\"type\":\"foo\",\"foo\":3}");
  one<BoxU>("box-payload", "{\"payload\":\"zz\"}");
  one<BoxU>("box-both", "{\"kind\":\"left\",\"payload\":\"zz\"}");
  one<BoxU>("box-rev", "{\"payload\":\"zz\",\"kind\":\"left\"}");
  one<TwoEmpty>("c1", "{}");
  one<TwoK>("c2", "{}");
  one<ValK>("c5", "{}");
  one<BothEmpty>("c6", "{}");
  one<MemberKey>("mk", "{\"k\":1,\"v\":5}");
  one<NamedVal>("c7", "{\"kind\":\"n\",\"n\":5}");
  one<NamedVal>("c7-rev", "{\"n\":5,\"kind\":\"n\"}");
  one<BothEmptyHueBox>("c10b", "{\"hue\":\"\"}");
  one<FlatBoth>("flat-both", "{}");
  one<RecEmpty>("rec-empty-name", "{}");
  return 0;
}
