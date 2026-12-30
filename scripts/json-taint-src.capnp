# Flatten schemas for the parity table.
# The flatten annotation is Cap'n Proto's. Each compiler records the bit
# it records. The row program builds the messages.

@0xb7c1e4a09d2f6483;

using C = import "/c.capnp";
$C.reflect;

struct FlattenOptions {
  prefix @0 :Text = "";
}

annotation flatten @0x82d3e852af0336bf (field, group, union) :FlattenOptions;

struct Node {
  k @0 :Int32;
  child @1 :Node $flatten();
}

struct CycleB {
  back @0 :CycleA $flatten();
  m @1 :UInt32;
}

struct CycleA {
  fwd @0 :CycleB $flatten();
  n @1 :UInt32;
}

struct TaintInBack {
  fwd @0 :TaintInLoop $flatten();
}

struct TaintInLoop {
  k @0 :UInt32;
  back @1 :TaintInBack $flatten();
}

struct TaintIn {
  k @0 :UInt32;
  c @1 :TaintInLoop $flatten();
}

struct TaintInBackR {
  fwd @0 :TaintInLoopR $flatten();
}

struct TaintInLoopR {
  k @0 :UInt32;
  back @1 :TaintInBackR $flatten();
}

struct TaintInR {
  k @0 :UInt32;
  c @1 :TaintInLoopR $flatten();
}

struct TaintReachB {
  a @0 :TaintReachA $flatten();
}

struct TaintReachA {
  b @0 :TaintReachB $flatten();
}

struct TaintReachMid {
  k @0 :UInt32;
  c @1 :TaintReachA $flatten();
}

struct TaintReach {
  k @0 :UInt32;
  x @1 :TaintReachMid $flatten();
}

struct TaintReachBR {
  a @0 :TaintReachAR $flatten();
}

struct TaintReachAR {
  b @0 :TaintReachBR $flatten();
}

struct TaintReachMidR {
  k @0 :UInt32;
  c @1 :TaintReachAR $flatten();
}

struct TaintReachR {
  k @0 :UInt32;
  x @1 :TaintReachMidR $flatten();
}

struct FlatText {
  t @0 :Text $flatten();
  k @1 :UInt32;
}
