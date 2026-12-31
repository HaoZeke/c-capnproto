/* Measurements of Cap'n Proto C++ 1.6.1 (tag v1.6.1, commit 354f098).
 * Meson test cpp14-oracle runs tests/cpp14-oracle-check.sh.
 * That script compiles this file when pkg-config reports capnp 1.6.1.
 * It compares stdout with tests/cpp14-oracle.out.
 * Another capnp version exits 77. A missing pkg-config exits 77.
 * A line named for init, adopt, or a far word is printed at that call.
 * A line named set, setone, or clear is printed immediately after that call. */
#include "cpp14-oracle.capnp.h"

#include <capnp/compat/json.h>
#include <capnp/compat/json.capnp.h>
#include <capnp/dynamic.h>
#include <capnp/message.h>
#include <capnp/schema-loader.h>
#include <capnp/schema.capnp.h>
#include <capnp/serialize-packed.h>
#include <kj/exception.h>
#include <kj/io.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

uint64_t load64(const void* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}

void printw(const char* name, uint64_t v) {
  std::printf("%s %016llx\n", name, (unsigned long long)v);
}

uint64_t segword(capnp::MessageBuilder& mb, unsigned seg, unsigned idx) {
  auto segs = mb.getSegmentsForOutput();
  return load64(&segs[seg][idx]);
}

class RawBuilder : public capnp::MessageBuilder {
 public:
  using MessageBuilder::MessageBuilder;
  kj::ArrayPtr<capnp::word> allocateSegment(unsigned n) override {
    void* p = std::calloc(n, sizeof(capnp::word));
    extra.push_back(p);
    return kj::arrayPtr(reinterpret_cast<capnp::word*>(p), n);
  }
  ~RawBuilder() noexcept(false) override {
    for (void* p : extra) std::free(p);
  }

 private:
  std::vector<void*> extra;
};

void isolated() {
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto obj = root.initAsAnyStruct(1, 0);
    printw("isolated8-init", segword(mb, 0, 0));
    obj.getDataSection()[0] = 0x5a;
    root.set(root.asReader());
    printw("isolated8-set", segword(mb, 0, 0));
    std::printf("isolated8-body %02x\n", obj.getDataSection()[0]);
  }
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto obj = root.initAsAnyStruct(2, 0);
    printw("isolated16-init", segword(mb, 0, 0));
    obj.getDataSection()[0] = 0x5a;
    root.set(root.asReader());
    printw("isolated16-set", segword(mb, 0, 0));
    std::printf("isolated16-body %02x\n", obj.getDataSection()[0]);
  }
}

void siblings() {
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto obj = root.initAsAnyStruct(1, 0);
    printw("sib8-init", segword(mb, 0, 0));
    obj.getDataSection()[0] = 0x5a;
    auto sib = mb.getOrphanage().newOrphan<Body8>();
    sib.get().setN(0x22);
    printw("sib8-orphan", segword(mb, 0, 0));
    root.set(root.asReader());
    printw("sib8-set", segword(mb, 0, 0));
    std::printf("sib8-body %02x sib8-byte %016llx\n", obj.getDataSection()[0],
                (unsigned long long)sib.get().getN());
  }
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto obj = root.initAsAnyStruct(2, 0);
    printw("sib16-init", segword(mb, 0, 0));
    obj.getDataSection()[0] = 0x5a;
    auto sib = mb.getOrphanage().newOrphan<Body8>();
    sib.get().setN(0x22);
    printw("sib16-orphan", segword(mb, 0, 0));
    root.set(root.asReader());
    printw("sib16-set", segword(mb, 0, 0));
    std::printf("sib16-body %02x sib16-byte %016llx\n", obj.getDataSection()[0],
                (unsigned long long)sib.get().getN());
  }
  {
    capnp::MallocMessageBuilder mb;
    auto msg = mb.initRoot<Msg>();
    auto a = msg.getUnused().initAsAnyStruct(1, 0);
    printw("ptr0-init", segword(mb, 0, 1));
    a.getDataSection()[0] = 0x5a;
    msg.initOne().setN(0x22);
    printw("ptr0-initone", segword(mb, 0, 1));
    msg.getUnused().set(msg.getUnused().asReader());
    printw("ptr0-set", segword(mb, 0, 1));
    std::printf("ptr0-body %02x ptr0-sib %016llx\n", a.getDataSection()[0],
                (unsigned long long)msg.getOne().getN());
  }
}

void gap() {
  {
    capnp::MallocMessageBuilder mb;
    auto msg = mb.initRoot<Msg>();
    auto hole = mb.getOrphanage().newOrphan<Body8>();
    hole.get().setN(0x11);
    auto one = mb.getOrphanage().newOrphan<Body8>();
    one.get().setN(0x5a);
    Body8::Builder old = one.get();
    msg.adoptOne(kj::mv(one));
    printw("gap8-adopt", segword(mb, 0, 2));
    msg.setOne(msg.getOne());
    printw("gap8-setone", segword(mb, 0, 2));
    std::printf("gap8-body %016llx gap8-gap %016llx\n",
                (unsigned long long)old.getN(),
                (unsigned long long)hole.get().getN());
  }
  {
    capnp::MallocMessageBuilder mb;
    auto msg = mb.initRoot<Msg16>();
    auto hole = mb.getOrphanage().newOrphan<Body8>();
    hole.get().setN(0x11);
    auto one = mb.getOrphanage().newOrphan<Body16>();
    one.get().setN(0x5a);
    Body16::Builder old = one.get();
    msg.adoptOne(kj::mv(one));
    printw("gap16-adopt", segword(mb, 0, 2));
    msg.setOne(msg.getOne());
    printw("gap16-setone", segword(mb, 0, 2));
    std::printf("gap16-body %016llx gap16-gap %016llx\n",
                (unsigned long long)old.getN(),
                (unsigned long long)hole.get().getN());
  }
}

void empty_slot() {
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    root.initAsAnyStruct(0, 0);
    printw("empty-init", segword(mb, 0, 0));
    root.set(root.asReader());
    printw("empty-set", segword(mb, 0, 0));
  }
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    root.initAsAnyStruct(0, 0);
    printw("empty-sib-init", segword(mb, 0, 0));
    auto sib = mb.getOrphanage().newOrphan<Body8>();
    sib.get().setN(0x22);
    printw("empty-sib-orphan", segword(mb, 0, 0));
    root.set(root.asReader());
    printw("empty-sib-set", segword(mb, 0, 0));
    std::printf("empty-sib-byte %016llx\n", (unsigned long long)sib.get().getN());
  }
}

void sections() {
  capnp::MallocMessageBuilder mb;
  auto root = mb.getRoot<capnp::AnyPointer>();
  auto wide = root.initAsAnyStruct(40000, 30000);
  std::printf("wide-data-bytes %zu wide-data-words %zu wide-ptrs %u\n",
              wide.getDataSection().size(), wide.getDataSection().size() / 8,
              wide.getPointerSection().size());
  auto both = root.initAsAnyStruct(65535, 65535);
  std::printf("max-data-bytes %zu max-data-words %zu max-ptrs %u\n",
              both.getDataSection().size(), both.getDataSection().size() / 8,
              both.getPointerSection().size());
}

void lists() {
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto list = root.initAs<capnp::List<Comp>>(1);
    list[0].setN(0x44);
    list[0].initChild().setN(0x11);
    std::printf("comp-before-n %016llx comp-before-child %016llx\n",
                (unsigned long long)list[0].getN(),
                (unsigned long long)list[0].getChild().getN());
    list.setWithCaveats(0, list[0].asReader());
    std::printf("comp-n %016llx comp-child %016llx\n",
                (unsigned long long)list[0].getN(),
                (unsigned long long)list[0].getChild().getN());
  }
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto list = root.initAs<capnp::List<capnp::Text>>(1);
    list.set(0, "hi");
    std::printf("text-before-len %zu\n", list[0].size());
    list.set(0, list[0]);
    auto t = list[0];
    std::printf("text-len %zu text-b0 %02x text-b1 %02x\n", t.size(),
                t.size() ? (unsigned)t[0] : 0u, t.size() > 1 ? (unsigned)t[1] : 0u);
  }
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto list = root.initAs<capnp::List<capnp::Data>>(1);
    list.init(0, 1)[0] = 0x5a;
    std::printf("data-before-b0 %02x\n", (unsigned)list[0][0]);
    list.set(0, list[0]);
    auto d = list[0];
    std::printf("data-len %zu data-b0 %02x\n", d.size(),
                d.size() ? (unsigned)d[0] : 0u);
  }
  {
    capnp::MallocMessageBuilder mb;
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto list = root.initAsAnyList(capnp::ElementSize::POINTER, 1)
                    .as<capnp::List<capnp::AnyPointer>>();
    list[0].initAsAnyStruct(1, 0).getDataSection()[0] = 0x11;
    std::printf("plist-before-b0 %02x\n",
                list[0].getAs<capnp::AnyStruct>().getDataSection()[0]);
    list[0].set(list[0].asReader());
    auto st = list[0].getAs<capnp::AnyStruct>();
    std::printf("plist-words %zu plist-b0 %02x\n", st.getDataSection().size() / 8,
                st.getDataSection().size() ? st.getDataSection()[0] : 0);
  }
}

int zero_run(const unsigned char* p, int n) {
  int i = 0;
  while (i < n && p[i] == 0) i++;
  return i;
}

void far_clear() {
  alignas(8) unsigned char raw[32 + 1024];
  auto* words = reinterpret_cast<capnp::word*>(raw);
  capnp::MessageBuilder::SegmentInit init;
  init.space = kj::arrayPtr(words, 4);
  init.wordsUsed = 4;

  std::memset(raw, 0xCD, sizeof raw);
  uint64_t far = 0x0a;
  uint64_t one = 0x0000000100000000ull;
  std::memcpy(raw, &far, 8);
  std::memcpy(raw + 8, &one, 8);
  raw[16] = 0x11;
  raw[24] = 0x22;
  std::printf("fit-before-w0 %016llx fit-before-b16 %02x\n",
              (unsigned long long)load64(raw), raw[16]);
  {
    RawBuilder b(kj::arrayPtr(&init, 1));
    b.getRoot<capnp::AnyPointer>().clear();
    std::printf(
        "fit-w0 %016llx fit-w1 %016llx fit-b16 %02x fit-b24 %02x fit-past %d\n",
        (unsigned long long)load64(raw), (unsigned long long)load64(raw + 8), raw[16],
        raw[24], zero_run(raw + 32, 1024));
  }

  std::memset(raw, 0xCD, sizeof raw);
  uint64_t claim = 100ull << 32;
  std::memcpy(raw, &far, 8);
  std::memcpy(raw + 8, &claim, 8);
  std::printf("over-before-w0 %016llx over-before-b16 %02x\n",
              (unsigned long long)load64(raw), raw[16]);
  {
    RawBuilder b(kj::arrayPtr(&init, 1));
    b.getRoot<capnp::AnyPointer>().clear();
    int body0 = 0;
    for (int i = 16; i < 32; i++)
      if (raw[i] == 0) body0++;
    std::printf(
        "over-w0 %016llx over-w1 %016llx over-body0 %d over-run16 %d over-816 %02x\n",
        (unsigned long long)load64(raw), (unsigned long long)load64(raw + 8), body0,
        zero_run(raw + 16, 900), raw[816]);
  }
}

void far_self() {
  alignas(8) capnp::word seg0[64];
  alignas(8) capnp::word seg1[4];
  std::memset(seg0, 0, sizeof seg0);
  std::memset(seg1, 0, sizeof seg1);
  uint64_t far = 0x0000000100000002ull;
  uint64_t tag = 0x0000000100000000ull;
  std::memcpy(seg0, &far, 8);
  std::memcpy(seg1, &tag, 8);
  reinterpret_cast<unsigned char*>(seg1 + 1)[0] = 0x5a;
  capnp::MessageBuilder::SegmentInit inits[2];
  inits[0].space = kj::arrayPtr(seg0, 64);
  inits[0].wordsUsed = 1;
  inits[1].space = kj::arrayPtr(seg1, 4);
  inits[1].wordsUsed = 2;
  {
    RawBuilder b(kj::arrayPtr(inits, 2));
    auto root = b.getRoot<capnp::AnyPointer>();
    printw("room-far", segword(b, 0, 0));
    root.set(root.asReader());
    printw("room-set", segword(b, 0, 0));
    std::printf("room-body %02x room-segs %u\n",
                reinterpret_cast<unsigned char*>(seg1 + 1)[0],
                (unsigned)b.getSegmentsForOutput().size());
  }

  {
    capnp::MallocMessageBuilder mb(501);
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto filler = root.initAs<capnp::Data>(4000);
    (void)filler;
    auto held = root.disownAs<capnp::Data>();
    auto obj = root.initAsAnyStruct(1, 0);
    obj.getDataSection()[0] = 0x5a;
    printw("full501-init", segword(mb, 0, 0));
    root.set(root.asReader());
    printw("full501-set", segword(mb, 0, 0));
    std::printf("full501-body %02x full501-segs %u full501-held %zu\n",
                obj.getDataSection()[0], (unsigned)mb.getSegmentsForOutput().size(),
                held.getReader().size());
  }
  {
    capnp::MallocMessageBuilder mb(1);
    auto root = mb.getRoot<capnp::AnyPointer>();
    auto filler = root.initAs<capnp::Data>(4000);
    (void)filler;
    auto held = root.disownAs<capnp::Data>();
    auto obj = root.initAsAnyStruct(1, 0);
    obj.getDataSection()[0] = 0x5a;
    printw("oneword-init", segword(mb, 0, 0));
    root.set(root.asReader());
    printw("oneword-set", segword(mb, 0, 0));
    std::printf("oneword-body %02x oneword-segs %u oneword-held %zu\n", obj.getDataSection()[0],
                (unsigned)mb.getSegmentsForOutput().size(), held.getReader().size());
  }
}

/* A builder chain of three structs, read with traversalLimitInWords 1.
 * The reader throws and leaves no document. The C encoder at the same
 * byte budget keeps the prefix develop keeps. */
void trav_chain() {
  capnp::MallocMessageBuilder mb;
  auto a = mb.getRoot<capnp::AnyPointer>().initAsAnyStruct(1, 1);
  a.getDataSection()[0] = 1;
  auto b = a.getPointerSection()[0].initAsAnyStruct(1, 1);
  b.getDataSection()[0] = 2;
  auto leaf = b.getPointerSection()[0].initAsAnyStruct(1, 0);
  leaf.getDataSection()[0] = 3;
  auto flat = capnp::messageToFlatArray(mb);
  capnp::ReaderOptions opts;
  opts.traversalLimitInWords = 1;
  try {
    capnp::FlatArrayMessageReader reader(flat, opts);
    auto root = reader.getRoot<capnp::AnyPointer>().getAs<capnp::AnyStruct>();
    auto mid = root.getPointerSection()[0].getAs<capnp::AnyStruct>();
    auto end = mid.getPointerSection()[0].getAs<capnp::AnyStruct>();
    std::printf("trav-chain-limit1 OK %u %u %u\n", root.getDataSection()[0],
                mid.getDataSection()[0], end.getDataSection()[0]);
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();
    std::printf("trav-chain-limit1 THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
}

/* The C encoder's typed list word: element size 7, count 1, offset 100.
 * 1.4.0 throws, so no document is the parity result. */
void list_past() {
  alignas(8) capnp::word words[2];
  uint64_t root = 1ull << 48;
  uint64_t field = 1ull | (100ull << 2) | (7ull << 32) | (1ull << 35);

  std::memset(words, 0, sizeof words);
  std::memcpy(&words[0], &root, 8);
  std::memcpy(&words[1], &field, 8);
  kj::ArrayPtr<const capnp::word> segs[1] = {kj::arrayPtr(words, 2)};
  capnp::SegmentArrayMessageReader reader(segs);
  try {
    auto obj = reader.getRoot<capnp::AnyPointer>().getAs<capnp::AnyStruct>();
    auto xs = obj.getPointerSection()[0].getAs<capnp::List<uint32_t>>();
    std::printf("list-past-u32 OK %u\n", xs.size());
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();
    std::printf("list-past-u32 THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
}

/* Two struct nodes. Each has one group field whose type is the other.
 * Neither node is a group, so the 1.6.1 SchemaLoader refuses the second
 * load. 1.4.0 loaded both. Its JsonCodec then threw cyclic JSON flattening. */
void group_cycle() {
  auto fill = [](capnp::schema::Node::Builder node, uint64_t id, uint64_t other,
                 const char* name) {
    node.setId(id);
    node.setDisplayName(name);
    node.setDisplayNamePrefixLength(0);
    node.setScopeId(0);
    auto s = node.initStruct();
    s.setDataWordCount(0);
    s.setPointerCount(0);
    s.setPreferredListEncoding(capnp::schema::ElementSize::EMPTY);
    s.setIsGroup(false);
    s.setDiscriminantCount(0);
    s.setDiscriminantOffset(0);
    auto f = s.initFields(1)[0];
    f.setName("g");
    f.setCodeOrder(0);
    f.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
    f.initOrdinal().setImplicit();
    f.initGroup().setTypeId(other);
  };
  capnp::MallocMessageBuilder a;
  capnp::MallocMessageBuilder b;

  fill(a.initRoot<capnp::schema::Node>(), 0x111, 0x222, "A");
  fill(b.initRoot<capnp::schema::Node>(), 0x222, 0x111, "B");
  capnp::SchemaLoader loader;
  capnp::Schema sa;
  try {
    sa = loader.load(a.getRoot<capnp::schema::Node>().asReader());
    loader.load(b.getRoot<capnp::schema::Node>().asReader());
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();

    std::printf("group-cycle LOAD-THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
    return;
  }
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sa);
    std::printf("group-cycle encoded\n");
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();

    std::printf("group-cycle THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
}

/* Root flattens to A, A flattens to B, and B's pointer flattens back to A.
 * The wire is three structs. Cap'n Proto 1.4.0 rejects that flatten cycle
 * when the codec loads the schema, the same shape as
 * JsonAnn.BuilderFlattenCycleMatches140. */
void hop_cycle() {
  auto fill = [](capnp::schema::Node::Builder node, uint64_t id, uint64_t other,
                 const char* name, const char* field) {
    node.setId(id);
    node.setDisplayName(name);
    node.setDisplayNamePrefixLength(0);
    node.setScopeId(0);
    auto s = node.initStruct();
    s.setDataWordCount(0);
    s.setPointerCount(1);
    s.setPreferredListEncoding(capnp::schema::ElementSize::INLINE_COMPOSITE);
    s.setIsGroup(false);
    s.setDiscriminantCount(0);
    s.setDiscriminantOffset(0);
    auto f = s.initFields(1)[0];
    f.setName(field);
    f.setCodeOrder(0);
    f.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
    f.initOrdinal().setImplicit();
    auto slot = f.initSlot();
    slot.setOffset(0);
    slot.initType().initStruct().setTypeId(other);
    slot.initDefaultValue().initStruct();
    slot.setHadExplicitDefault(false);
    auto ann = f.initAnnotations(1)[0];
    ann.setId(0x82d3e852af0336bfull);
    ann.initValue().initStruct().initAs<capnp::json::FlattenOptions>();
  };
  capnp::MallocMessageBuilder rb, ab, bb;

  fill(rb.initRoot<capnp::schema::Node>(), 0x111, 0x222, "R", "a");
  fill(ab.initRoot<capnp::schema::Node>(), 0x222, 0x333, "A", "b");
  fill(bb.initRoot<capnp::schema::Node>(), 0x333, 0x222, "B", "a");
  capnp::SchemaLoader loader;
  auto sr = loader.load(rb.getRoot<capnp::schema::Node>().asReader());
  loader.load(ab.getRoot<capnp::schema::Node>().asReader());
  loader.load(bb.getRoot<capnp::schema::Node>().asReader());

  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(sr.asStruct());
  auto a = root.init("a").as<capnp::DynamicStruct>();
  auto b = a.init("b").as<capnp::DynamicStruct>();
  auto segs = msg.getSegmentsForOutput();
  if (segs.size() == 1 && segs[0].size() == 4) {
    auto* words = const_cast<capnp::word*>(segs[0].begin());
    int32_t off = -2;
    uint64_t back = (1ull << 48) | static_cast<uint32_t>(off << 2);
    std::memcpy(&words[3], &back, 8);
  }
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sr);
    auto text = codec.encode(root.asReader());
    std::printf("hop-cycle OK %s\n", text.cStr());
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();

    std::printf("hop-cycle THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
  (void)a;
  (void)b;
}

/* Union arms a and b both carry the JSON name "".
 * Cap'n Proto 1.4.0 throws inserted row already exists in table. */
void empty_union_name() {
  capnp::MallocMessageBuilder nb;
  auto node = nb.initRoot<capnp::schema::Node>();

  node.setId(0x111);
  node.setDisplayName("U");
  node.setDisplayNamePrefixLength(0);
  node.setScopeId(0);
  auto s = node.initStruct();
  s.setDataWordCount(1);
  s.setPointerCount(0);
  s.setPreferredListEncoding(capnp::schema::ElementSize::INLINE_COMPOSITE);
  s.setIsGroup(false);
  s.setDiscriminantCount(2);
  s.setDiscriminantOffset(0);
  auto fields = s.initFields(2);
  const char* names[2] = {"a", "b"};
  for (int i = 0; i < 2; i++) {
    auto f = fields[i];

    f.setName(names[i]);
    f.setCodeOrder(i);
    f.setDiscriminantValue(static_cast<uint16_t>(i));
    f.initOrdinal().setImplicit();
    auto slot = f.initSlot();
    slot.setOffset(1);
    slot.initType().setInt32();
    slot.initDefaultValue().setInt32(0);
    slot.setHadExplicitDefault(false);
    auto ann = f.initAnnotations(1)[0];
    ann.setId(0xfa5b1fd61c2e7c3dull);
    ann.initValue().setText("");
  }
  capnp::SchemaLoader loader;
  auto su = loader.load(nb.getRoot<capnp::schema::Node>().asReader());
  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(su.asStruct());
  root.set("b", 9);
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(su);
    auto text = codec.encode(root.asReader());
    std::printf("empty-union-name OK %s\n", text.cStr());
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();

    std::printf("empty-union-name THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
}

/* P flattens A and A flattens P. A's pointer stays null.
 * Cap'n Proto 1.4.0 throws cyclic JSON flattening detected. */
void two_type_cycle() {
  auto fill = [](capnp::schema::Node::Builder node, uint64_t id, uint64_t other,
                 const char* name, const char* field, int pointers) {
    node.setId(id);
    node.setDisplayName(name);
    node.setDisplayNamePrefixLength(0);
    node.setScopeId(0);
    auto s = node.initStruct();
    s.setDataWordCount(1);
    s.setPointerCount(pointers);
    s.setPreferredListEncoding(capnp::schema::ElementSize::INLINE_COMPOSITE);
    s.setIsGroup(false);
    s.setDiscriminantCount(0);
    s.setDiscriminantOffset(0);
    auto fields = s.initFields(2);
    auto k = fields[0];
    k.setName("k");
    k.setCodeOrder(0);
    k.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
    k.initOrdinal().setImplicit();
    auto ks = k.initSlot();
    ks.setOffset(0);
    ks.initType().setInt32();
    ks.initDefaultValue().setInt32(0);
    ks.setHadExplicitDefault(false);
    auto f = fields[1];
    f.setName(field);
    f.setCodeOrder(1);
    f.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
    f.initOrdinal().setImplicit();
    auto slot = f.initSlot();
    slot.setOffset(0);
    slot.initType().initStruct().setTypeId(other);
    slot.initDefaultValue().initStruct();
    slot.setHadExplicitDefault(false);
    auto ann = f.initAnnotations(1)[0];
    ann.setId(0x82d3e852af0336bfull);
    ann.initValue().initStruct().initAs<capnp::json::FlattenOptions>();
  };
  capnp::MallocMessageBuilder pb, ab;

  fill(pb.initRoot<capnp::schema::Node>(), 0x111, 0x222, "P", "a", 1);
  fill(ab.initRoot<capnp::schema::Node>(), 0x222, 0x111, "A", "p", 1);
  capnp::SchemaLoader loader;
  auto sp = loader.load(pb.getRoot<capnp::schema::Node>().asReader());
  loader.load(ab.getRoot<capnp::schema::Node>().asReader());
  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(sp.asStruct());
  root.set("k", 1);
  auto child = root.init("a").as<capnp::DynamicStruct>();
  child.set("k", 2);
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sp);
    auto text = codec.encode(root.asReader());
    std::printf("two-type-cycle OK %s\n", text.cStr());
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();

    std::printf("two-type-cycle THROW ");
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
}

void fill_flat(capnp::schema::Node::Builder node, uint64_t id, uint64_t other,
               const char *name, const char *scalar, const char *field) {
  node.setId(id);
  node.setDisplayName(name);
  node.setDisplayNamePrefixLength(0);
  node.setScopeId(0);
  auto s = node.initStruct();
  s.setDataWordCount(1);
  s.setPointerCount(1);
  s.setPreferredListEncoding(capnp::schema::ElementSize::INLINE_COMPOSITE);
  s.setIsGroup(false);
  s.setDiscriminantCount(0);
  s.setDiscriminantOffset(0);
  auto fields = s.initFields(2);
  auto k = fields[0];
  k.setName(scalar);
  k.setCodeOrder(0);
  k.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
  k.initOrdinal().setImplicit();
  auto ks = k.initSlot();
  ks.setOffset(0);
  ks.initType().setInt32();
  ks.initDefaultValue().setInt32(0);
  ks.setHadExplicitDefault(false);
  auto f = fields[1];
  f.setName(field);
  f.setCodeOrder(1);
  f.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
  f.initOrdinal().setImplicit();
  auto slot = f.initSlot();
  slot.setOffset(0);
  slot.initType().initStruct().setTypeId(other);
  slot.initDefaultValue().initStruct();
  slot.setHadExplicitDefault(false);
  auto ann = f.initAnnotations(1)[0];
  ann.setId(0x82d3e852af0336bfull);
  ann.initValue().initStruct().initAs<capnp::json::FlattenOptions>();
}

void print_throw(const char *label, const kj::Exception &e) {
  const char *d = e.getDescription().cStr();

  std::printf("%s THROW ", label);
  for (const char *p = d; *p != 0; p++)
    std::printf("%c", *p == '\n' ? ' ' : *p);
  std::printf("\n");
}

/* P flattens A and A flattens P. The scalars are k and m.
 * Cap'n Proto 1.4.0 throws cyclic JSON flattening detected. */
void distinct_two_type_cycle() {
  capnp::MallocMessageBuilder pb, ab;

  fill_flat(pb.initRoot<capnp::schema::Node>(), 0x311, 0x322, "P", "k", "a");
  fill_flat(ab.initRoot<capnp::schema::Node>(), 0x322, 0x311, "A", "m", "p");
  capnp::SchemaLoader loader;
  auto sp = loader.load(pb.getRoot<capnp::schema::Node>().asReader());
  loader.load(ab.getRoot<capnp::schema::Node>().asReader());
  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(sp.asStruct());
  root.set("k", 1);
  auto child = root.init("a").as<capnp::DynamicStruct>();
  child.set("m", 2);
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sp);
    auto text = codec.encode(root.asReader());
    std::printf("distinct-two-type OK %s\n", text.cStr());
  } catch (const kj::Exception &e) {
    print_throw("distinct-two-type", e);
  }
}

/* R flattens P. P and A flatten each other.
 * shared selects one scalar name. Distinct selects r, p, and a.
 * Cap'n Proto 1.4.0 throws cyclic JSON flattening detected. */
void outer_parent_cycle(int shared, const char *label) {
  const char *rs = shared ? "k" : "r";
  const char *ps = shared ? "k" : "p";
  const char *as = shared ? "k" : "a";
  capnp::MallocMessageBuilder rb, pb, ab;

  fill_flat(rb.initRoot<capnp::schema::Node>(), 0x411, 0x422, "R", rs, "p");
  fill_flat(pb.initRoot<capnp::schema::Node>(), 0x422, 0x433, "P", ps, "a");
  fill_flat(ab.initRoot<capnp::schema::Node>(), 0x433, 0x422, "A", as, "p");
  capnp::SchemaLoader loader;
  auto sr = loader.load(rb.getRoot<capnp::schema::Node>().asReader());
  loader.load(pb.getRoot<capnp::schema::Node>().asReader());
  loader.load(ab.getRoot<capnp::schema::Node>().asReader());
  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(sr.asStruct());
  root.set(rs, 1);
  auto p = root.init("p").as<capnp::DynamicStruct>();
  p.set(ps, 2);
  auto a = p.init("a").as<capnp::DynamicStruct>();
  a.set(as, 3);
  a.init("p").as<capnp::DynamicStruct>().set(ps, 4);
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sr);
    auto text = codec.encode(root.asReader());
    std::printf("%s OK %s\n", label, text.cStr());
  } catch (const kj::Exception &e) {
    print_throw(label, e);
  }
}

/* Two types on each of two layers. Fields a and b flatten with
 * prefixes a and b. The second layer flattens back to the first.
 * Cap'n Proto 1.4.0 throws cyclic JSON flattening detected.
 * The row name is prefixed-cdag. */
void prefixed_cdag_cycle() {
  auto fill = [](capnp::schema::Node::Builder node, uint64_t id, const char *name,
                 uint64_t to_a, uint64_t to_b, int with_int) {
    node.setId(id);
    node.setDisplayName(name);
    node.setDisplayNamePrefixLength(0);
    node.setScopeId(0);
    auto s = node.initStruct();
    int nfields = with_int ? 3 : 2;

    s.setDataWordCount(with_int ? 1 : 0);
    s.setPointerCount(2);
    s.setPreferredListEncoding(capnp::schema::ElementSize::INLINE_COMPOSITE);
    s.setIsGroup(false);
    s.setDiscriminantCount(0);
    s.setDiscriminantOffset(0);
    auto fields = s.initFields(nfields);
    int at = 0;

    if (with_int) {
      auto t = fields[at++];

      t.setName("t");
      t.setCodeOrder(0);
      t.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
      t.initOrdinal().setImplicit();
      auto ts = t.initSlot();
      ts.setOffset(0);
      ts.initType().setInt32();
      ts.initDefaultValue().setInt32(0);
      ts.setHadExplicitDefault(false);
    }
    const char *names[2] = {"a", "b"};
    const char *prefs[2] = {"a", "b"};
    uint64_t targets[2] = {to_a, to_b};
    for (int i = 0; i < 2; i++) {
      auto f = fields[at++];

      f.setName(names[i]);
      f.setCodeOrder(with_int ? i + 1 : i);
      f.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
      f.initOrdinal().setImplicit();
      auto slot = f.initSlot();
      slot.setOffset(i);
      slot.initType().initStruct().setTypeId(targets[i]);
      slot.initDefaultValue().initStruct();
      slot.setHadExplicitDefault(false);
      auto ann = f.initAnnotations(1)[0];
      ann.setId(0x82d3e852af0336bfull);
      auto opts = ann.initValue().initStruct().initAs<capnp::json::FlattenOptions>();
      opts.setPrefix(prefs[i]);
    }
  };
  capnp::MallocMessageBuilder a0, b0, a1, b1;

  fill(a0.initRoot<capnp::schema::Node>(), 0x511, "A", 0x533, 0x544, 1);
  fill(b0.initRoot<capnp::schema::Node>(), 0x522, "B", 0x533, 0x544, 0);
  fill(a1.initRoot<capnp::schema::Node>(), 0x533, "A", 0x511, 0x522, 1);
  fill(b1.initRoot<capnp::schema::Node>(), 0x544, "B", 0x511, 0x522, 0);
  capnp::SchemaLoader loader;
  auto sa = loader.load(a0.getRoot<capnp::schema::Node>().asReader());
  loader.load(b0.getRoot<capnp::schema::Node>().asReader());
  loader.load(a1.getRoot<capnp::schema::Node>().asReader());
  loader.load(b1.getRoot<capnp::schema::Node>().asReader());
  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(sa.asStruct());
  root.set("t", 1);
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sa);
    auto text = codec.encode(root.asReader());
    std::printf("prefixed-cdag OK %s\n", text.cStr());
  } catch (const kj::Exception &e) {
    print_throw("prefixed-cdag", e);
  }
}

/* Outer k flattens into Mid(k). Mid flattens into A, and A and B
 * flatten each other. Mid stays off that cycle. The scalars share
 * the name k. Cap'n Proto 1.4.0 throws cyclic JSON flattening
 * detected. The row name is outer-mid-shared. */
void outer_mid_shared() {
  auto fill_ptr = [](capnp::schema::Node::Builder node, uint64_t id, uint64_t other,
                     const char *name, const char *field) {
    node.setId(id);
    node.setDisplayName(name);
    node.setDisplayNamePrefixLength(0);
    node.setScopeId(0);
    auto s = node.initStruct();
    s.setDataWordCount(0);
    s.setPointerCount(1);
    s.setPreferredListEncoding(capnp::schema::ElementSize::INLINE_COMPOSITE);
    s.setIsGroup(false);
    s.setDiscriminantCount(0);
    s.setDiscriminantOffset(0);
    auto f = s.initFields(1)[0];
    f.setName(field);
    f.setCodeOrder(0);
    f.setDiscriminantValue(capnp::schema::Field::NO_DISCRIMINANT);
    f.initOrdinal().setImplicit();
    auto slot = f.initSlot();
    slot.setOffset(0);
    slot.initType().initStruct().setTypeId(other);
    slot.initDefaultValue().initStruct();
    slot.setHadExplicitDefault(false);
    auto ann = f.initAnnotations(1)[0];
    ann.setId(0x82d3e852af0336bfull);
    ann.initValue().initStruct().initAs<capnp::json::FlattenOptions>();
  };
  capnp::MallocMessageBuilder rb, mb, ab, bb;

  fill_flat(rb.initRoot<capnp::schema::Node>(), 0x611, 0x622, "R", "k", "x");
  fill_flat(mb.initRoot<capnp::schema::Node>(), 0x622, 0x633, "M", "k", "c");
  fill_ptr(ab.initRoot<capnp::schema::Node>(), 0x633, 0x644, "A", "b");
  fill_ptr(bb.initRoot<capnp::schema::Node>(), 0x644, 0x633, "B", "a");
  capnp::SchemaLoader loader;
  auto sr = loader.load(rb.getRoot<capnp::schema::Node>().asReader());
  loader.load(mb.getRoot<capnp::schema::Node>().asReader());
  loader.load(ab.getRoot<capnp::schema::Node>().asReader());
  loader.load(bb.getRoot<capnp::schema::Node>().asReader());
  capnp::MallocMessageBuilder msg;
  auto root = msg.initRoot<capnp::DynamicStruct>(sr.asStruct());
  root.set("k", 1);
  auto mid = root.init("x").as<capnp::DynamicStruct>();
  mid.set("k", 2);
  auto a = mid.init("c").as<capnp::DynamicStruct>();
  auto b = a.init("b").as<capnp::DynamicStruct>();
  b.init("a");
  capnp::JsonCodec codec;
  try {
    codec.handleByAnnotation(sr);
    auto text = codec.encode(root.asReader());
    std::printf("outer-mid-shared OK %s\n", text.cStr());
  } catch (const kj::Exception &e) {
    print_throw("outer-mid-shared", e);
  }
}

/* A Link chain is one struct, then a one-element composite list, repeated.
 * totalSize accepts depth 32. Depth 33 throws Message is too deeply-nested. */
void nest_link(int depth, const char *name) {
  capnp::MallocMessageBuilder mb;
  auto cur = mb.getRoot<capnp::AnyPointer>().initAsAnyStruct(1, 1);

  cur.getDataSection()[0] = 1;
  for (int i = 2; i <= depth; i++) {
    auto lst = cur.getPointerSection()[0].initAsListOfAnyStruct(1, 1, 1);
    auto el = lst[0];

    el.getDataSection()[0] = static_cast<unsigned char>(i);
    cur = el;
  }
  auto flat = capnp::messageToFlatArray(mb);
  capnp::FlatArrayMessageReader reader(flat);
  try {
    auto node = reader.getRoot<capnp::AnyPointer>().getAs<capnp::AnyStruct>();
    unsigned last = node.getDataSection()[0];
    int seen = 1;

    while (node.getPointerSection().size() > 0 && !node.getPointerSection()[0].isNull()) {
      auto lst = node.getPointerSection()[0].getAs<capnp::AnyList>().as<capnp::List<capnp::AnyStruct>>();
      if (lst.size() == 0)
        break;
      node = lst[0];
      last = node.getDataSection()[0];
      seen++;
    }
    std::printf("%s OK depth %d k %u\n", name, seen, last);
  } catch (const kj::Exception& e) {
    const char* d = e.getDescription().cStr();

    std::printf("%s THROW ", name);
    for (const char* p = d; *p != 0; p++)
      std::printf("%c", *p == '\n' ? ' ' : *p);
    std::printf("\n");
  }
}

void packed() {
  alignas(8) capnp::word words[4];
  std::memset(words, 0, sizeof words);
  unsigned char* b = reinterpret_cast<unsigned char*>(words);
  for (int i = 0; i < 8; i++) b[i] = 0x11;
  for (int i = 8; i < 16; i++) b[i] = 0x01;
  b[8] = 0x00;
  for (int i = 16; i < 24; i++) b[i] = 0x01;
  b[16] = 0x00;
  b[17] = 0x00;
  for (int i = 24; i < 32; i++) b[i] = 0x22;
  kj::ArrayPtr<const capnp::word> seg = kj::arrayPtr(words, 4);
  kj::VectorOutputStream out;
  capnp::writePackedMessage(out, kj::arrayPtr(&seg, 1));
  auto packed = out.getArray();
  std::printf("pack-bytes");
  for (auto c : packed) std::printf(" %02x", c);
  std::printf("\n");
  std::printf("pack-ff-run");
  for (size_t i = 0; i + 9 < packed.size(); i++) {
    if (packed[i] == 0xff) {
      std::printf(" %u", packed[i + 9]);
      i += 9;
    }
  }
  std::printf("\n");
}

}  // namespace

int main() {
  std::printf("capnp-version %d.%d.%d\n", CAPNP_VERSION_MAJOR, CAPNP_VERSION_MINOR,
              CAPNP_VERSION_MICRO);
  isolated();
  siblings();
  gap();
  empty_slot();
  sections();
  lists();
  far_clear();
  far_self();
  trav_chain();
  packed();
  list_past();
  group_cycle();
  hop_cycle();
  nest_link(32, "nest-link-32");
  nest_link(33, "nest-link-33");
  empty_union_name();
  two_type_cycle();
  distinct_two_type_cycle();
  outer_parent_cycle(1, "outer-shared");
  outer_parent_cycle(0, "outer-distinct");
  prefixed_cdag_cycle();
  outer_mid_shared();
  return 0;
}
