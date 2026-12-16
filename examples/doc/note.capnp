@0x8f3a1c2d4e5b6071;

using C = import "/c.capnp";
$C.fieldgetset;
$C.reflect;

struct Note {
  id @0 :UInt32 = 1;
  body @1 :Text = "none";
}
