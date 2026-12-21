@0x9a1b2c3d4e5f6789;

struct Diamond {
  a @0 :Diamond;
  b @1 :Diamond;
}

struct Child {
  k @0 :UInt64;
}

struct Elem {
  c @0 :Child;
}

struct Fan {
  xs @0 :List(Elem);
}
