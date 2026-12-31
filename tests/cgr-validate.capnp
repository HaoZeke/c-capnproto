@0xb1f6617c0e8d6922;
struct S {
  a @0 :UInt64;
  b @1 :Bool;
  g :group { x @2 :UInt32; }
  u :union { p @3 :UInt8; q @4 :Text; }
}
struct T {
  t @0 :UInt64;
  h :group { y @1 :UInt16; }
}
