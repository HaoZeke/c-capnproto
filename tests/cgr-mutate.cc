// Reads a CodeGeneratorRequest for tests/cgr-validate.capnp on stdin,
// applies one named change, and writes it to stdout.
// Cap'n Proto C++ 1.6.1 capnpc-c++ refuses each changed request except
// group-big, where it grows S to the 9 data words of S.g.
#include <capnp/message.h>
#include <capnp/serialize.h>
#include <capnp/schema.capnp.h>
#include <kj/io.h>
#include <cstring>
#include <map>
#include <string>

using namespace capnp;

int main(int argc, char **argv) {
  std::string mode = argc > 1 ? argv[1] : "none";
  StreamFdMessageReader in(0);
  MallocMessageBuilder out;
  out.setRoot(in.getRoot<schema::CodeGeneratorRequest>());
  auto req = out.getRoot<schema::CodeGeneratorRequest>();
  std::map<std::string, schema::Node::Builder> by;
  for (auto n : req.getNodes()) by.emplace(std::string(n.getDisplayName().cStr()), n);
  auto S = by.at("cgr-validate.capnp:S"), T = by.at("cgr-validate.capnp:T");
  auto Sg = by.at("cgr-validate.capnp:S.g"), Su = by.at("cgr-validate.capnp:S.u");
  auto field = [](schema::Node::Builder n, const char *name) {
    for (auto f : n.getStruct().getFields())
      if (f.getName().asString() == name) return f;
    abort();
  };
  if (mode == "u64-offset") field(S, "a").getSlot().setOffset(0x20000000u);
  else if (mode == "bool-offset") field(S, "b").getSlot().setOffset(0xffffffffu);
  else if (mode == "ptr-offset") field(Su, "q").getSlot().setOffset(0xffffffffu);
  else if (mode == "disc-offset") Su.getStruct().setDiscriminantOffset(0x7fffffffu);
  else if (mode == "group-scope") Sg.setScopeId(T.getId());
  else if (mode == "group-shared") field(T, "h").getGroup().setTypeId(Sg.getId());
  else if (mode == "group-not-group") field(S, "g").getGroup().setTypeId(T.getId());
  else if (mode == "disc-offset-max") Su.getStruct().setDiscriminantOffset(0xffffffffu);
  else if (mode == "disc-offset-past") Su.getStruct().setDiscriminantOffset(
      S.getStruct().getDataWordCount() * 4u);
  else if (mode == "u64-offset-wrap") field(S, "a").getSlot().setOffset(0x7fffffffu);
  else if (mode == "u64-offset-past") field(S, "a").getSlot().setOffset(
      S.getStruct().getDataWordCount());
  else if (mode == "disc-count-more") T.getStruct().setDiscriminantCount(2);
  else if (mode == "disc-count-less") Su.getStruct().setDiscriminantCount(3);
  else if (mode == "disc-count-one") {
    Su.getStruct().setDiscriminantCount(1);
    field(Su, "q").setDiscriminantValue(0xffff);
  }
  else if (mode == "group-scope-zero") Sg.setScopeId(0);
  else if (mode == "group-flag") Sg.getStruct().setIsGroup(false);
  else if (mode == "group-big") Sg.getStruct().setDataWordCount(9);
  else if (mode != "none") return 2;
  kj::FdOutputStream os(1);
  writeMessage(os, out);
  return 0;
}
