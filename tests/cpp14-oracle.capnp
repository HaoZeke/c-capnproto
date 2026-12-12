@0xa1b2c3d4e5f60718;

struct Body8 {
  n @0 :UInt64;
}

struct Body16 {
  n @0 :UInt64;
  extra @1 :UInt64;
}

struct Comp {
  n @0 :UInt64;
  child @1 :Body8;
}

struct Msg {
  unused @0 :AnyPointer;
  one @1 :Body8;
}

struct Msg16 {
  unused @0 :AnyPointer;
  one @1 :Body16;
}
