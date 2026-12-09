# Schema for the Cap'n Proto 1.4.0 JsonCodec probe. Field layout matches
# tests/jsonann.capnp. Annotations are the official json.capnp ids.
@0xe7c3a91b04d25f69;
using Json = import "/capnp/compat/json.capnp";

struct DefaultNest {
  value @0 :Text;
}

enum Hue {
  red @0;
  green @1 $Json.name("verde");
  blue @2;
}

struct Doc $Json.discriminator(name = "kind") {
  fullName @0 :Text $Json.name("full_name");
  age @1 :UInt16;

  flat :group $Json.flatten() {
    foo @2 :UInt32;
    bar @3 :Text;
    inner :group $Json.flatten() {
      qux @4 :Text;
    }
  }

  pref :group $Json.flatten(prefix = "p.") {
    a @5 :Text;
    b @6 :UInt32 $Json.name("bee");
  }

  union {
    n @7 :UInt32;
    t @8 :Text;
    v @9 :Void;
  }

  tagged :union $Json.flatten() $Json.discriminator(valueName = "payload") {
    left @10 :Text;
    right @11 :UInt32 $Json.name("right_n");
  }

  raw @12 :Data;
  b64 @13 :Data $Json.base64;
  hx @14 :Data $Json.hex;
  hue @15 :Hue;

  nest :group {
    city @16 :Text $Json.name("town");
  }

  defaultNest @17 :DefaultNest = (value = "default") $Json.flatten();
}

struct Pay {
  value @0 :Text;
}

struct ArmBox $Json.discriminator(name = "type") {
  union {
    foo @0 :UInt32;
    bar @1 :Pay $Json.flatten();
  }
}

struct InnerU $Json.discriminator(name = "kind", valueName = "payload") {
  union {
    left @0 :Text;
    right @1 :UInt32;
  }
}

struct BoxU {
  box @0 :InnerU $Json.flatten();
  n @1 :Int32;
}

struct TwoEmpty {
  a @0 :UInt32 $Json.name("");
  b @1 :UInt32 $Json.name("");
}

struct TwoK {
  a @0 :UInt32 $Json.name("k");
  b @1 :UInt32 $Json.name("k");
}

struct ValK $Json.discriminator(valueName = "k") {
  keep @0 :UInt32 $Json.name("k");
  union {
    n @1 :UInt32;
    t @2 :Text;
  }
}

struct BothEmpty $Json.discriminator(name = "", valueName = "") {
  union {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct NamedVal $Json.discriminator(name = "kind", valueName = "payload") {
  union {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct MemberKey $Json.discriminator(valueName = "v") {
  keep @0 :UInt32 $Json.name("k");
  union {
    arm @1 :UInt32 $Json.name("k");
    other @2 :Text;
  }
}

enum BothEmptyHue {
  a @0 $Json.name("");
  b @1 $Json.name("");
}

struct BothEmptyHueBox {
  hue @0 :BothEmptyHue;
}

struct FlatBoth {
  u :union $Json.flatten() $Json.discriminator(name = "", valueName = "") {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct RecEmpty {
  next @0 :RecEmpty;
  a @1 :UInt32 $Json.name("");
  b @2 :UInt32 $Json.name("");
}
