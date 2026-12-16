/* Measurements of Cap'n Proto C++ 1.4.0 (tag v1.4.0, commit 8b892a8).
 * Meson test cpp14-oracle runs tests/cpp14-oracle-check.sh.
 * That script compiles this file when pkg-config reports capnp 1.4.0.
 * It compares stdout with tests/cpp14-oracle.out.
 * Another capnp version exits 77. A missing pkg-config exits 77.
 * A line named for init, adopt, or a far word is printed at that call.
 * A line named set, setone, or clear is printed immediately after that call. */
#include "cpp14-oracle.capnp.h"

#include <capnp/serialize-packed.h>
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
  std::printf("capnp-tag v1.4.0 8b892a8\n");
  isolated();
  siblings();
  gap();
  empty_slot();
  sections();
  lists();
  far_clear();
  far_self();
  packed();
  return 0;
}
