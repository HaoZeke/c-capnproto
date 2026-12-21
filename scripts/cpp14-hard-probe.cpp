/* Cap'n Proto 1.4.0 probe for a far pointer into a segment the reader
 * has not handed out yet.
 *
 * Hold is one Int32 and one Leaf pointer. The pointer is a double-far
 * whose landing pad is segment 1. Segment 2 is the leaf, and one run
 * leaves that segment unloaded. traversalLimitInWords is swept. The
 * lines record getSegment counts and whether the failure text is a
 * traversal limit or an unknown segment.
 *
 * Build when pkg-config reports capnp 1.4.0 and capnpc 1.4.0:
 *   c++ -std=c++14 $(pkg-config --cflags capnp) \
 *     scripts/cpp14-hard-probe.cpp \
 *     $(pkg-config --libs capnpc) $(pkg-config --libs capnp) -pthread
 */
#include <capnp/dynamic.h>
#include <capnp/message.h>
#include <capnp/schema-parser.h>
#include <kj/exception.h>
#include <kj/filesystem.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <utility>
#include <vector>

namespace {

int calls[8];

struct Seg {
  const uint64_t *w;
  size_t n;
};

class ProbeReader : public capnp::MessageReader {
 public:
  ProbeReader(capnp::ReaderOptions opts, const std::vector<Seg> *segs)
      : capnp::MessageReader(opts), segs_(segs) {}

  kj::ArrayPtr<const capnp::word> getSegment(unsigned int id) override {
    if (id < 8)
      calls[id]++;
    if (segs_ == nullptr || id >= segs_->size() || (*segs_)[id].n == 0 ||
        (*segs_)[id].w == nullptr)
      return nullptr;
    return kj::ArrayPtr<const capnp::word>(
        reinterpret_cast<const capnp::word *>((*segs_)[id].w), (*segs_)[id].n);
  }

 private:
  const std::vector<Seg> *segs_;
};

const char *kind_of(kj::StringPtr text) {
  if (strstr(text.cStr(), "traversal") != nullptr)
    return "traversal";
  if (strstr(text.cStr(), "segment") != nullptr)
    return "unknown-segment";
  return "other";
}

void dump_calls(void) {
  int i;

  printf(" calls");
  for (i = 0; i < 4; i++)
    printf(" s%d=%d", i, calls[i]);
}

void run_one(capnp::StructSchema schema, const char *name, uint64_t limit,
             const std::vector<Seg> &segs) {
  capnp::ReaderOptions opts;
  opts.traversalLimitInWords = limit;
  opts.nestingLimit = 64;
  memset(calls, 0, sizeof calls);
  ProbeReader reader(opts, &segs);
  printf("%s limit %llu", name, (unsigned long long) limit);
  try {
    auto root = reader.getRoot<capnp::DynamicStruct>(schema);
    printf(" root=ok");
    try {
      auto inner = root.get("inner");
      (void) inner;
      printf(" field=ok");
    } catch (const kj::Exception &e) {
      printf(" field=%s", kind_of(e.getDescription()));
    }
  } catch (const kj::Exception &e) {
    printf(" root=%s", kind_of(e.getDescription()));
  }
  dump_calls();
  printf("\n");
}

void sweep(capnp::StructSchema schema, const char *name,
           const std::vector<Seg> &segs) {
  static const uint64_t limits[] = {1, 2, 3, 4, 5, 6, 8, 16};
  size_t i;

  for (i = 0; i < sizeof limits / sizeof limits[0]; i++)
    run_one(schema, name, limits[i], segs);
}

}  // namespace

int main(void) {
  static const char schema_text[] =
      "@0x9f1c0a6e5d4b3a21;\n"
      "struct Leaf {\n"
      "  x @0 :UInt32;\n"
      "}\n"
      "struct Hold {\n"
      "  k @0 :Int32;\n"
      "  inner @1 :Leaf;\n"
      "}\n";
  /* Root struct pointer, one data word, one pointer word, offset 0. */
  static const uint64_t root_ptr = (1ull << 32) | (1ull << 48);
  /* k = 7, then a double-far to segment 1 at word 0. */
  static const uint64_t body[] = {7ull, 6ull | (1ull << 32)};
  /* Landing pad: far to segment 2, tag is a 1-word struct. */
  static const uint64_t pad[] = {2ull | (2ull << 32), 1ull << 32};
  static const uint64_t leaf[] = {9ull};
  /* Single far from the field into segment 1, which starts unloaded. */
  static const uint64_t single_body[] = {7ull, 2ull | (1ull << 32)};
  static const uint64_t single_pad[] = {0ull};
  auto dir = kj::newInMemoryDirectory(kj::nullClock());
  capnp::SchemaParser parser;
  capnp::StructSchema hold;

  dir->openFile(kj::Path::parse("hold.capnp"),
                kj::WriteMode::CREATE | kj::WriteMode::CREATE_PARENT)
      ->writeAll(schema_text);
  hold = parser.parseFromDirectory(*dir, kj::Path::parse("hold.capnp"), nullptr)
             .getNested("Hold")
             .asStruct();

  /* Segment 0 is the root pointer plus the Hold body. Segment 2 is absent. */
  {
    std::vector<Seg> segs(2);
    uint64_t s0[3];

    s0[0] = root_ptr;
    s0[1] = body[0];
    s0[2] = body[1];
    segs[0] = {s0, 3};
    segs[1] = {pad, 2};
    sweep(hold, "dfar-missing", segs);
  }

  /* Same pad. Segment 2 is present, so a charge that pays for the pad
   * fetches it. A charge that stops on the pad leaves it unloaded. */
  {
    std::vector<Seg> segs(3);
    uint64_t s0[3];

    s0[0] = root_ptr;
    s0[1] = body[0];
    s0[2] = body[1];
    segs[0] = {s0, 3};
    segs[1] = {pad, 2};
    segs[2] = {leaf, 1};
    sweep(hold, "dfar-live", segs);
  }

  /* Single far into a segment getRoot has not asked for. The landing
   * word is one word. A budget that pays for the root and stops before
   * that word leaves segment 1 unloaded. */
  {
    std::vector<Seg> segs(2);
    uint64_t s0[3];

    s0[0] = root_ptr;
    s0[1] = single_body[0];
    s0[2] = single_body[1];
    segs[0] = {s0, 3};
    segs[1] = {single_pad, 1};
    sweep(hold, "far-unloaded", segs);
  }
  return 0;
}
