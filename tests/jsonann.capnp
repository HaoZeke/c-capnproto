# $Json annotations exercised by the dynamic codec: renamed fields,
# flattened groups, discriminators, base64 and hex.

@0xe7c3a91b04d25f68;
using C = import "/c.capnp";
$C.reflect;

struct FlattenOptions {
  prefix @0 :Text = "";
}

struct DefaultNest {
  value @0 :Text;
}

struct DiscriminatorOptions {
  name @0 :Text;
  valueName @1 :Text;
}

annotation name @0xfa5b1fd61c2e7c3d (field, enumerant, group, union) :Text;
annotation flatten @0x82d3e852af0336bf (field, group, union) :FlattenOptions;
annotation discriminator @0xcfa794e8d19a0162 (struct, union) :DiscriminatorOptions;
annotation base64 @0xd7d879450a253e4b (field) :Void;
annotation hex @0xf061e22f0ae5c7b5 (field) :Void;

enum Hue {
  red @0;
  green @1 $name("verde");
  blue @2;
}

struct Doc $discriminator(name = "kind") {
  fullName @0 :Text $name("full_name");
  age @1 :UInt16;

  flat :group $flatten() {
    foo @2 :UInt32;
    bar @3 :Text;
    inner :group $flatten() {
      qux @4 :Text;
    }
  }

  pref :group $flatten(prefix = "p.") {
    a @5 :Text;
    b @6 :UInt32 $name("bee");
  }

  union {
    n @7 :UInt32;
    t @8 :Text;
    v @9 :Void;
  }

  tagged :union $flatten() $discriminator(valueName = "payload") {
    left @10 :Text;
    right @11 :UInt32 $name("right_n");
  }

  raw @12 :Data;
  b64 @13 :Data $base64;
  hx @14 :Data $hex;
  hue @15 :Hue;

  nest :group {
    city @16 :Text $name("town");
  }

  defaultNest @17 :DefaultNest = (value = "default") $flatten();
}

struct Pay {
  value @0 :Text;
}

struct ArmBox $discriminator(name = "type") {
  union {
    foo @0 :UInt32;
    bar @1 :Pay $flatten();
  }
}

struct InnerU $discriminator(name = "kind", valueName = "payload") {
  union {
    left @0 :Text;
    right @1 :UInt32;
  }
}

struct BoxU {
  box @0 :InnerU $flatten();
  n @1 :Int32;
}

struct Node {
  label @0 :Text;
  kids @1 :List(Node);
  n @2 :Int32;
}

struct TwoEmpty {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct TwoK {
  a @0 :UInt32 $name("k");
  b @1 :UInt32 $name("k");
}

struct ValK $discriminator(valueName = "k") {
  keep @0 :UInt32 $name("k");
  union {
    n @1 :UInt32;
    t @2 :Text;
  }
}

struct BothEmpty $discriminator(name = "", valueName = "") {
  union {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct NamedVal $discriminator(name = "kind", valueName = "payload") {
  union {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct MemberKey $discriminator(valueName = "v") {
  keep @0 :UInt32 $name("k");
  union {
    arm @1 :UInt32 $name("k");
    other @2 :Text;
  }
}

enum BothEmptyHue {
  a @0 $name("");
  b @1 $name("");
}

struct BothEmptyHueBox {
  hue @0 :BothEmptyHue;
}

struct FlatBoth {
  u :union $flatten() $discriminator(name = "", valueName = "") {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct RecEmpty {
  next @0 :RecEmpty;
  a @1 :UInt32 $name("");
  b @2 :UInt32 $name("");
}

struct CycleB {
  back @0 :CycleA $flatten();
  m @1 :UInt32;
}

struct CycleA {
  fwd @0 :CycleB $flatten();
  n @1 :UInt32;
}

struct Wide0 { x @0 :UInt8; }
struct Wide1 { p @0 :Wide0 $flatten(); }
struct Wide2 { p @0 :Wide1 $flatten(); }
struct Wide3 { p @0 :Wide2 $flatten(); }
struct Wide4 { p @0 :Wide3 $flatten(); }
struct Wide5 { p @0 :Wide4 $flatten(); }
struct Wide6 { p @0 :Wide5 $flatten(); }
struct Wide7 { p @0 :Wide6 $flatten(); }
struct Wide8 { p @0 :Wide7 $flatten(); }
struct Wide9 { p @0 :Wide8 $flatten(); }
struct Wide10 { p @0 :Wide9 $flatten(); }
struct Wide11 { p @0 :Wide10 $flatten(); }
struct Wide12 { p @0 :Wide11 $flatten(); }
struct Wide13 { p @0 :Wide12 $flatten(); }
struct Wide14 { p @0 :Wide13 $flatten(); }
struct Wide15 { p @0 :Wide14 $flatten(); }
struct Wide16 { p @0 :Wide15 $flatten(); }
struct Wide17 { p @0 :Wide16 $flatten(); }
struct Wide18 { p @0 :Wide17 $flatten(); }
struct Wide19 { p @0 :Wide18 $flatten(); }
struct Wide20 { p @0 :Wide19 $flatten(); }
struct Wide21 { p @0 :Wide20 $flatten(); }
struct Wide22 { p @0 :Wide21 $flatten(); }
struct Wide23 { p @0 :Wide22 $flatten(); }
struct Wide24 { p @0 :Wide23 $flatten(); }
struct Wide25 { p @0 :Wide24 $flatten(); }
struct Wide26 { p @0 :Wide25 $flatten(); }
struct Wide27 { p @0 :Wide26 $flatten(); }
struct Wide28 { p @0 :Wide27 $flatten(); }
struct Wide29 { p @0 :Wide28 $flatten(); }
struct Wide30 { p @0 :Wide29 $flatten(); }
struct Wide31 { p @0 :Wide30 $flatten(); }
struct Wide32 { p @0 :Wide31 $flatten(); }
struct Wide33 { p @0 :Wide32 $flatten(); }
struct Wide34 { p @0 :Wide33 $flatten(); }
struct Wide35 { p @0 :Wide34 $flatten(); }
struct Wide36 { p @0 :Wide35 $flatten(); }
struct Wide37 { p @0 :Wide36 $flatten(); }
struct Wide38 { p @0 :Wide37 $flatten(); }
struct Wide39 { p @0 :Wide38 $flatten(); }
struct Wide40 { p @0 :Wide39 $flatten(); }
struct Wide41 { p @0 :Wide40 $flatten(); }
struct Wide42 { p @0 :Wide41 $flatten(); }
struct Wide43 { p @0 :Wide42 $flatten(); }
struct Wide44 { p @0 :Wide43 $flatten(); }
struct Wide45 { p @0 :Wide44 $flatten(); }
struct Wide46 { p @0 :Wide45 $flatten(); }
struct Wide47 { p @0 :Wide46 $flatten(); }
struct Wide48 { p @0 :Wide47 $flatten(); }
struct Wide49 { p @0 :Wide48 $flatten(); }
struct Wide50 { p @0 :Wide49 $flatten(); }
struct Wide51 { p @0 :Wide50 $flatten(); }
struct Wide52 { p @0 :Wide51 $flatten(); }
struct Wide53 { p @0 :Wide52 $flatten(); }
struct Wide54 { p @0 :Wide53 $flatten(); }
struct Wide55 { p @0 :Wide54 $flatten(); }
struct Wide56 { p @0 :Wide55 $flatten(); }
struct Wide57 { p @0 :Wide56 $flatten(); }
struct Wide58 { p @0 :Wide57 $flatten(); }
struct Wide59 { p @0 :Wide58 $flatten(); }
struct Wide60 { p @0 :Wide59 $flatten(); }
struct Wide61 { p @0 :Wide60 $flatten(); }
struct Wide62 { p @0 :Wide61 $flatten(); }
struct Wide63 { p @0 :Wide62 $flatten(); }
struct WideBad { a @0 :UInt8 $name(""); b @1 :UInt8 $name(""); }
struct WideRoot { g @0 :Wide63 $flatten(); b @1 :WideBad $flatten(); }

struct KeyPair {
  a @0 :UInt32 $name("k");
  b @1 :UInt32 $name("k");
}

struct KeyPairList {
  xs @0 :List(KeyPair);
}

struct HueList {
  xs @0 :List(BothEmptyHue);
}

struct OtherPair {
  a @0 :UInt32 $name("k");
  b @1 :UInt32 $name("k");
}

struct HoldsOther {
  inner @0 :OtherPair;
}

struct HoldsOtherList {
  xs @0 :List(HoldsOther);
}

struct SelfList {
  kids @0 :List(SelfList);
  n @1 :UInt32;
}

struct Dup {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct DupText {
  xs @0 :List(Dup);
}

struct GEmpty {
  g :group {
    a @0 :UInt32 $name("");
    b @1 :UInt32 $name("");
  }
}

struct NamedBoth {
  u :union $discriminator(name = "", valueName = "") {
    n @0 :UInt32;
    t @1 :Text;
  }
}

struct GClash {
  u :union $discriminator(name = "k") {
    k @0 :UInt32;
    t @1 :Text;
  }
}

struct FlatWrap {
  pad @2 :UInt32;
  g :group $flatten() {
    u :union $discriminator(name = "", valueName = "") {
      n @0 :UInt32;
      t @1 :Text;
    }
  }
}

struct AbsentDup {
  p @0 :Dup;
}

struct AbsentArm {
  union {
    good @0 :UInt32;
    bad :group {
      a @1 :UInt32 $name("");
      b @2 :UInt32 $name("");
    }
  }
}

struct OneEmpty {
  n @0 :UInt32 $name("");
}

struct DiscEmpty $discriminator(name = "") {
  v @0 :UInt32;
  union {
    n @1 :Void;
    t @2 :Text;
  }
}

enum BlankHue {
  blank @0 $name("");
  red @1;
}

struct OneHue {
  hue @0 :BlankHue;
}

enum DupHue {
  a @0 $name("x");
  b @1 $name("x");
}

struct HueField {
  hue @0 :DupHue;
}

struct HueFieldList {
  xs @0 :List(HueField);
}

struct HueGroup {
  g :group {
    hue @0 :DupHue;
  }
}

struct HueFlat {
  g :group $flatten() {
    hue @0 :DupHue;
  }
}

struct PrefixNames {
  a @0 :UInt32 $name("a");
  b @1 :UInt32 $name("ab");
}

struct CycleDup {
  a @0 :UInt32 $name("k");
  b @1 :UInt32 $name("k");
  next @2 :CycleDup;
}

struct CycleDupList {
  xs @0 :List(CycleDup);
}

enum ManyHue {
  u0 @0;
  u1 @1;
  u2 @2;
  u3 @3;
  u4 @4;
  u5 @5;
  u6 @6;
  u7 @7;
  u8 @8;
  u9 @9;
  u10 @10;
  u11 @11;
  u12 @12;
  u13 @13;
  u14 @14;
  u15 @15;
  u16 @16;
  u17 @17;
  u18 @18;
  u19 @19;
  u20 @20;
  u21 @21;
  u22 @22;
  u23 @23;
  u24 @24;
  u25 @25;
  u26 @26;
  u27 @27;
  u28 @28;
  u29 @29;
  u30 @30;
  u31 @31;
  u32 @32;
  u33 @33;
  u34 @34;
  u35 @35;
  u36 @36;
  u37 @37;
  u38 @38;
  u39 @39;
  u40 @40;
  u41 @41;
  u42 @42;
  u43 @43;
  u44 @44;
  u45 @45;
  u46 @46;
  u47 @47;
  u48 @48;
  u49 @49;
  u50 @50;
  u51 @51;
  u52 @52;
  u53 @53;
  u54 @54;
  u55 @55;
  u56 @56;
  u57 @57;
  u58 @58;
  u59 @59;
  u60 @60;
  u61 @61;
  u62 @62;
  u63 @63;
  u64 @64;
  u65 @65;
  u66 @66;
  u67 @67;
  u68 @68;
  u69 @69;
  u70 @70;
  u71 @71;
  u72 @72;
  u73 @73;
  u74 @74;
  u75 @75;
  u76 @76;
  u77 @77;
  u78 @78;
  u79 @79;
  u80 @80;
  u81 @81;
  u82 @82;
  u83 @83;
  u84 @84;
  u85 @85;
  u86 @86;
  u87 @87;
  u88 @88;
  u89 @89;
  u90 @90;
  u91 @91;
  u92 @92;
  u93 @93;
  u94 @94;
  u95 @95;
  u96 @96;
  u97 @97;
  u98 @98;
  u99 @99;
  u100 @100;
  u101 @101;
  u102 @102;
  u103 @103;
  u104 @104;
  u105 @105;
  u106 @106;
  u107 @107;
  u108 @108;
  u109 @109;
  u110 @110;
  u111 @111;
  u112 @112;
  u113 @113;
  u114 @114;
  u115 @115;
  u116 @116;
  u117 @117;
  u118 @118;
  u119 @119;
  u120 @120;
  u121 @121;
  u122 @122;
  u123 @123;
  u124 @124;
  u125 @125;
  u126 @126;
  u127 @127;
  u128 @128;
  u129 @129;
  u130 @130;
  u131 @131;
  u132 @132;
  u133 @133;
  u134 @134;
  u135 @135;
  u136 @136;
  u137 @137;
  u138 @138;
  u139 @139;
  u140 @140;
  u141 @141;
  u142 @142;
  u143 @143;
  u144 @144;
  u145 @145;
  u146 @146;
  u147 @147;
  u148 @148;
  u149 @149;
  u150 @150;
  u151 @151;
  u152 @152;
  u153 @153;
  u154 @154;
  u155 @155;
  u156 @156;
  u157 @157;
  u158 @158;
  u159 @159;
  u160 @160;
  u161 @161;
  u162 @162;
  u163 @163;
  u164 @164;
  u165 @165;
  u166 @166;
  u167 @167;
  u168 @168;
  u169 @169;
  u170 @170;
  u171 @171;
  u172 @172;
  u173 @173;
  u174 @174;
  u175 @175;
  u176 @176;
  u177 @177;
  u178 @178;
  u179 @179;
  u180 @180;
  u181 @181;
  u182 @182;
  u183 @183;
  u184 @184;
  u185 @185;
  u186 @186;
  u187 @187;
  u188 @188;
  u189 @189;
  u190 @190;
  u191 @191;
  u192 @192;
  u193 @193;
  u194 @194;
  u195 @195;
  u196 @196;
  u197 @197;
  u198 @198;
  u199 @199;
  u200 @200;
  u201 @201;
  u202 @202;
  u203 @203;
  u204 @204;
  u205 @205;
  u206 @206;
  u207 @207;
  u208 @208;
  u209 @209;
  u210 @210;
  u211 @211;
  u212 @212;
  u213 @213;
  u214 @214;
  u215 @215;
  u216 @216;
  u217 @217;
  u218 @218;
  u219 @219;
  u220 @220;
  u221 @221;
  u222 @222;
  u223 @223;
  u224 @224;
  u225 @225;
  u226 @226;
  u227 @227;
  u228 @228;
  u229 @229;
  u230 @230;
  u231 @231;
  u232 @232;
  u233 @233;
  u234 @234;
  u235 @235;
  u236 @236;
  u237 @237;
  u238 @238;
  u239 @239;
  u240 @240;
  u241 @241;
  u242 @242;
  u243 @243;
  u244 @244;
  u245 @245;
  u246 @246;
  u247 @247;
  u248 @248;
  u249 @249;
  u250 @250;
  u251 @251;
  u252 @252;
  u253 @253;
  u254 @254;
  u255 @255;
  u256 @256;
}

struct ManyNames {
  e @0 :ManyHue;
}

enum ManyDupHue {
  w0 @0;
  w1 @1;
  w2 @2;
  w3 @3;
  w4 @4;
  w5 @5;
  w6 @6;
  w7 @7;
  w8 @8;
  w9 @9;
  w10 @10;
  w11 @11;
  w12 @12;
  w13 @13;
  w14 @14;
  w15 @15;
  w16 @16;
  w17 @17;
  w18 @18;
  w19 @19;
  w20 @20;
  w21 @21;
  w22 @22;
  w23 @23;
  w24 @24;
  w25 @25;
  w26 @26;
  w27 @27;
  w28 @28;
  w29 @29;
  w30 @30;
  w31 @31;
  w32 @32;
  w33 @33;
  w34 @34;
  w35 @35;
  w36 @36;
  w37 @37;
  w38 @38;
  w39 @39;
  w40 @40;
  w41 @41;
  w42 @42;
  w43 @43;
  w44 @44;
  w45 @45;
  w46 @46;
  w47 @47;
  w48 @48;
  w49 @49;
  w50 @50;
  w51 @51;
  w52 @52;
  w53 @53;
  w54 @54;
  w55 @55;
  w56 @56;
  w57 @57;
  w58 @58;
  w59 @59;
  w60 @60;
  w61 @61;
  w62 @62;
  w63 @63;
  w64 @64;
  w65 @65;
  w66 @66;
  w67 @67;
  w68 @68;
  w69 @69;
  w70 @70;
  w71 @71;
  w72 @72;
  w73 @73;
  w74 @74;
  w75 @75;
  w76 @76;
  w77 @77;
  w78 @78;
  w79 @79;
  w80 @80;
  w81 @81;
  w82 @82;
  w83 @83;
  w84 @84;
  w85 @85;
  w86 @86;
  w87 @87;
  w88 @88;
  w89 @89;
  w90 @90;
  w91 @91;
  w92 @92;
  w93 @93;
  w94 @94;
  w95 @95;
  w96 @96;
  w97 @97;
  w98 @98;
  w99 @99;
  w100 @100;
  w101 @101;
  w102 @102;
  w103 @103;
  w104 @104;
  w105 @105;
  w106 @106;
  w107 @107;
  w108 @108;
  w109 @109;
  w110 @110;
  w111 @111;
  w112 @112;
  w113 @113;
  w114 @114;
  w115 @115;
  w116 @116;
  w117 @117;
  w118 @118;
  w119 @119;
  w120 @120;
  w121 @121;
  w122 @122;
  w123 @123;
  w124 @124;
  w125 @125;
  w126 @126;
  w127 @127;
  w128 @128;
  w129 @129;
  w130 @130;
  w131 @131;
  w132 @132;
  w133 @133;
  w134 @134;
  w135 @135;
  w136 @136;
  w137 @137;
  w138 @138;
  w139 @139;
  w140 @140;
  w141 @141;
  w142 @142;
  w143 @143;
  w144 @144;
  w145 @145;
  w146 @146;
  w147 @147;
  w148 @148;
  w149 @149;
  w150 @150;
  w151 @151;
  w152 @152;
  w153 @153;
  w154 @154;
  w155 @155;
  w156 @156;
  w157 @157;
  w158 @158;
  w159 @159;
  w160 @160;
  w161 @161;
  w162 @162;
  w163 @163;
  w164 @164;
  w165 @165;
  w166 @166;
  w167 @167;
  w168 @168;
  w169 @169;
  w170 @170;
  w171 @171;
  w172 @172;
  w173 @173;
  w174 @174;
  w175 @175;
  w176 @176;
  w177 @177;
  w178 @178;
  w179 @179;
  w180 @180;
  w181 @181;
  w182 @182;
  w183 @183;
  w184 @184;
  w185 @185;
  w186 @186;
  w187 @187;
  w188 @188;
  w189 @189;
  w190 @190;
  w191 @191;
  w192 @192;
  w193 @193;
  w194 @194;
  w195 @195;
  w196 @196;
  w197 @197;
  w198 @198;
  w199 @199;
  w200 @200;
  w201 @201;
  w202 @202;
  w203 @203;
  w204 @204;
  w205 @205;
  w206 @206;
  w207 @207;
  w208 @208;
  w209 @209;
  w210 @210;
  w211 @211;
  w212 @212;
  w213 @213;
  w214 @214;
  w215 @215;
  w216 @216;
  w217 @217;
  w218 @218;
  w219 @219;
  w220 @220;
  w221 @221;
  w222 @222;
  w223 @223;
  w224 @224;
  w225 @225;
  w226 @226;
  w227 @227;
  w228 @228;
  w229 @229;
  w230 @230;
  w231 @231;
  w232 @232;
  w233 @233;
  w234 @234;
  w235 @235;
  w236 @236;
  w237 @237;
  w238 @238;
  w239 @239;
  w240 @240;
  w241 @241;
  w242 @242;
  w243 @243;
  w244 @244;
  w245 @245;
  w246 @246;
  w247 @247;
  w248 @248;
  w249 @249;
  w250 @250;
  w251 @251;
  w252 @252;
  w253 @253;
  w254 @254;
  w255 @255;
  w256 @256 $name("w0");
}

struct ManyDup {
  e @0 :ManyDupHue;
}

enum DupEnum {
  a @0 $name("x");
  b @1 $name("x");
}

enum PlainEnum {
  a @0;
  b @1;
}

struct ParamBox(T) {
  value @0 :T;
}

struct Top {
  g :group $flatten() {
    a @0 :UInt32 $name("");
    b @1 :UInt32 $name("");
    back @2 :Top $flatten();
  }
}

struct TopRev {
  g :group $flatten() {
    back @0 :TopRev $flatten();
    a @1 :UInt32 $name("");
    b @2 :UInt32 $name("");
  }
}

struct AboveLate {
  n @0 :UInt32;
  d @1 :DupLate $flatten();
}

struct DupLate {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
  back @2 :OtherLate $flatten();
}

struct OtherLate {
  n @0 :UInt32;
  d @1 :DupLate $flatten();
}

struct OtherEarly {
  n @0 :UInt32;
  d @1 :DupEarly $flatten();
}

struct DupEarly {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
  back @2 :OtherEarly $flatten();
}

struct AboveEarly {
  n @0 :UInt32;
  d @1 :DupEarly $flatten();
}

struct AcycDup {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct EarlyBit {
  d @0 :AcycDup $flatten();
  back @1 :EarlyWrap $flatten();
}

struct EarlyWrap {
  n @0 :UInt32;
  m @1 :EarlyBit $flatten();
}

struct LateBit {
  back @0 :LateWrap $flatten();
  d @1 :AcycDup $flatten();
}

struct LateWrap {
  n @0 :UInt32;
  m @1 :LateBit $flatten();
}

# Keys joined across $flatten, in both declaration orders. Each case is
# written twice, the second copy (suffix R) in the reverse order.

# GroupClash, order A
struct GroupClash {
  a @0 :UInt8;
  g :group $flatten() {
    b @1 :UInt8 $name("a");
  }
}

# GroupClash, order R
struct GroupClashR {
  g :group $flatten() {
    b @0 :UInt8 $name("a");
  }
  a @1 :UInt8;
}

# SameName, order A
struct SameParent {
  a @0 :UInt32;
  c @1 :SameChild $flatten();
}

struct SameChild {
  a @0 :UInt32;
}

# SameName, order R
struct SameChildR {
  a @0 :UInt32;
}

struct SameParentR {
  a @0 :UInt32;
  c @1 :SameChildR $flatten();
}

# Sib, order A
struct Sib {
  g :group $flatten() {
    x @0 :UInt32 $name("k");
  }
  h :group $flatten() {
    y @1 :UInt32 $name("k");
  }
}

# Sib, order R
struct SibR {
  h :group $flatten() {
    y @0 :UInt32 $name("k");
  }
  g :group $flatten() {
    x @1 :UInt32 $name("k");
  }
}

# TwoA, order A
struct TwoA {
  x @0 :TwoAx $flatten();
  y @1 :TwoAy $flatten();
}

struct TwoAx {
  a @0 :UInt32;
}

struct TwoAy {
  a @0 :UInt32;
}

# TwoA, order R
struct TwoAyR {
  a @0 :UInt32;
}

struct TwoAxR {
  a @0 :UInt32;
}

struct TwoAR {
  x @0 :TwoAxR $flatten();
  y @1 :TwoAyR $flatten();
}

# PrefBad, order A
struct PrefBad {
  pa @0 :UInt32 $name("p.a");
  c @1 :PrefBadKid $flatten(prefix = "p.");
}

struct PrefBadKid {
  a @0 :UInt32;
  b @1 :UInt32;
}

# PrefBad, order R
struct PrefBadKidR {
  a @0 :UInt32;
  b @1 :UInt32;
}

struct PrefBadR {
  pa @0 :UInt32 $name("p.a");
  c @1 :PrefBadKidR $flatten(prefix = "p.");
}

# PBad, order A
struct PBad {
  pa @0 :UInt32;
  c @1 :PBadKid $flatten(prefix = "p");
}

struct PBadKid {
  a @0 :UInt32;
}

# PBad, order R
struct PBadKidR {
  a @0 :UInt32;
}

struct PBadR {
  pa @0 :UInt32;
  c @1 :PBadKidR $flatten(prefix = "p");
}

# Diamond, order A
struct Dia1 {
  a @0 :Dia0 $flatten();
  b @1 :Dia0 $flatten();
}

struct Dia0 {
  x @0 :UInt32;
}

# Diamond, order R
struct Dia0R {
  x @0 :UInt32;
}

struct Dia1R {
  a @0 :Dia0R $flatten();
  b @1 :Dia0R $flatten();
}

# FlatTag, order A
struct FlatTag {
  k @0 :UInt32 $name("u");
  u :union $flatten() $discriminator() {
    n @1 :UInt32;
    t @2 :Text;
  }
}

# FlatTag, order R
struct FlatTagR {
  u :union $flatten() $discriminator() {
    n @0 :UInt32;
    t @1 :Text;
  }
  k @2 :UInt32 $name("u");
}

# Nest, order A
struct Nest {
  k @0 :UInt32;
  m @1 :NestMid $flatten();
}

struct NestMid {
  l @0 :NestLeaf $flatten();
}

struct NestLeaf {
  k @0 :UInt32;
}

# Nest, order R
struct NestLeafR {
  k @0 :UInt32;
}

struct NestMidR {
  l @0 :NestLeafR $flatten();
}

struct NestR {
  k @0 :UInt32;
  m @1 :NestMidR $flatten();
}

# CrossEmpty, order A
struct CrossEmpty {
  a @0 :UInt32 $name("");
  g @1 :CrossKid $flatten();
}

struct CrossKid {
  b @0 :UInt32 $name("");
}

# CrossEmpty, order R
struct CrossKidR {
  b @0 :UInt32 $name("");
}

struct CrossEmptyR {
  a @0 :UInt32 $name("");
  g @1 :CrossKidR $flatten();
}

# SibEmpty, order A
struct SibEmpty {
  x @0 :SibEmptyX $flatten();
  y @1 :SibEmptyY $flatten();
}

struct SibEmptyX {
  a @0 :UInt32 $name("");
}

struct SibEmptyY {
  b @0 :UInt32 $name("");
}

# SibEmpty, order R
struct SibEmptyYR {
  b @0 :UInt32 $name("");
}

struct SibEmptyXR {
  a @0 :UInt32 $name("");
}

struct SibEmptyR {
  x @0 :SibEmptyXR $flatten();
  y @1 :SibEmptyYR $flatten();
}

# PreEmpty, order A
struct PreEmpty {
  p @0 :UInt32;
  c @1 :PreEmptyKid $flatten(prefix = "p");
}

struct PreEmptyKid {
  a @0 :UInt32 $name("");
  b @1 :UInt32;
}

# PreEmpty, order R
struct PreEmptyKidR {
  a @0 :UInt32 $name("");
  b @1 :UInt32;
}

struct PreEmptyR {
  p @0 :UInt32;
  c @1 :PreEmptyKidR $flatten(prefix = "p");
}

# FlatBothU, order A
struct FlatBothU {
  n @0 :UInt32;
  u @1 :FlatBothUKid $flatten();
}

struct FlatBothUKid $discriminator(name = "", valueName = "") {
  union {
    a @0 :UInt32;
    b @1 :Text;
  }
}

# FlatBothU, order R
struct FlatBothUKidR $discriminator(name = "", valueName = "") {
  union {
    a @0 :UInt32;
    b @1 :Text;
  }
}

struct FlatBothUR {
  n @0 :UInt32;
  u @1 :FlatBothUKidR $flatten();
}

# UFlatBad, order A
struct UFlatBad {
  k @0 :UInt32;
  union {
    x @1 :UFlatBadKid $flatten();
    y @2 :Text;
  }
}

struct UFlatBadKid {
  a @0 :UInt32 $name("k");
}

# UFlatBad, order R
struct UFlatBadKidR {
  a @0 :UInt32 $name("k");
}

struct UFlatBadR {
  k @0 :UInt32;
  union {
    x @1 :UFlatBadKidR $flatten();
    y @2 :Text;
  }
}

# OkParent, order A
struct OkParent {
  a @0 :UInt32;
  c @1 :OkKid $flatten();
}

struct OkKid {
  b @0 :UInt32;
}

# OkParent, order R
struct OkKidR {
  b @0 :UInt32;
}

struct OkParentR {
  a @0 :UInt32;
  c @1 :OkKidR $flatten();
}

# PrefOk, order A
struct PrefOk {
  a @0 :UInt32;
  c @1 :PrefOkKid $flatten(prefix = "p.");
}

struct PrefOkKid {
  a @0 :UInt32;
  b @1 :UInt32;
}

# PrefOk, order R
struct PrefOkKidR {
  a @0 :UInt32;
  b @1 :UInt32;
}

struct PrefOkR {
  a @0 :UInt32;
  c @1 :PrefOkKidR $flatten(prefix = "p.");
}

# POk, order A
struct POk {
  a @0 :UInt32;
  c @1 :POkKid $flatten(prefix = "p");
}

struct POkKid {
  a @0 :UInt32;
}

# POk, order R
struct POkKidR {
  a @0 :UInt32;
}

struct POkR {
  a @0 :UInt32;
  c @1 :POkKidR $flatten(prefix = "p");
}

# UniqueParent, order A
struct UniqueParent {
  c @0 :UniqueKid $flatten();
}

struct UniqueKid {
  p @0 :UInt32;
}

# UniqueParent, order R
struct UniqueKidR {
  p @0 :UInt32;
}

struct UniqueParentR {
  c @0 :UniqueKidR $flatten();
}

# OnlyEmpty, order A
struct OnlyEmpty {
  a @0 :UInt32 $name("");
  m @1 :UInt32;
}

# OnlyEmpty, order R
struct OnlyEmptyR {
  m @0 :UInt32;
  a @1 :UInt32 $name("");
}

# NestOk, order A
struct NestOk {
  n @0 :UInt32;
  g :group {
    a @1 :UInt32 $name("");
    b @2 :UInt32;
  }
}

# NestOk, order R
struct NestOkR {
  g :group {
    b @0 :UInt32;
    a @1 :UInt32 $name("");
  }
  n @2 :UInt32;
}

# DiscEmpty, order A
struct DiscEmptyC $discriminator(name = "") {
  v @0 :UInt32;
  union {
    n @1 :Void;
    t @2 :Text;
  }
}

# DiscEmpty, order R
struct DiscEmptyCR $discriminator(name = "") {
  union {
    n @0 :Void;
    t @1 :Text;
  }
  v @2 :UInt32;
}

# FlatCtl, order A
struct FlatCtl {
  n @0 :UInt32;
  c @1 :FlatCtlKid $flatten();
}

struct FlatCtlKid {
  a @0 :UInt32 $name("");
}

# FlatCtl, order R
struct FlatCtlKidR {
  a @0 :UInt32 $name("");
}

struct FlatCtlR {
  n @0 :UInt32;
  c @1 :FlatCtlKidR $flatten();
}

# OneEmpty, order A
struct OneEmptyC {
  a @0 :UInt32 $name("");
}

# OneEmpty, order R
struct OneEmptyCR {
  a @0 :UInt32 $name("");
}

# UFlatOk, order A
struct UFlatOk {
  union {
    x @0 :UFlatOkX $flatten();
    y @1 :UFlatOkY $flatten();
  }
}

struct UFlatOkX {
  a @0 :UInt32 $name("k");
}

struct UFlatOkY {
  b @0 :UInt32 $name("k");
}

# UFlatOk, order R
struct UFlatOkYR {
  b @0 :UInt32 $name("k");
}

struct UFlatOkXR {
  a @0 :UInt32 $name("k");
}

struct UFlatOkR {
  union {
    x @0 :UFlatOkXR $flatten();
    y @1 :UFlatOkYR $flatten();
  }
}

# Rev2, order A
struct Rev2A {
  p @0 :Rev2Parent $flatten();
  d @1 :Rev2Dup $flatten();
}

struct Rev2Dup {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct Rev2Cycle {
  back @0 :Rev2A $flatten();
}

struct Rev2Parent {
  c @0 :Rev2Cycle $flatten();
}

# Rev2, order R
struct Rev2ParentR {
  c @0 :Rev2CycleR $flatten();
}

struct Rev2CycleR {
  back @0 :Rev2AR $flatten();
}

struct Rev2DupR {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct Rev2AR {
  p @0 :Rev2ParentR $flatten();
  d @1 :Rev2DupR $flatten();
}

# Rev7, order A
struct Rev7A {
  b @0 :Rev7B $flatten();
}

struct Rev7B {
  c @0 :Rev7C $flatten();
}

struct Rev7C {
  d @0 :Rev7Dup $flatten();
  back @1 :Rev7A $flatten();
}

struct Rev7Dup {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

# Rev7, order R
struct Rev7DupR {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct Rev7CR {
  d @0 :Rev7DupR $flatten();
  back @1 :Rev7AR $flatten();
}

struct Rev7BR {
  c @0 :Rev7CR $flatten();
}

struct Rev7AR {
  b @0 :Rev7BR $flatten();
}

# TaintIn, order A
struct TaintIn {
  k @0 :UInt32;
  c @1 :TaintInLoop $flatten();
}

struct TaintInLoop {
  k @0 :UInt32;
  back @1 :TaintInBack $flatten();
}

struct TaintInBack {
  fwd @0 :TaintInLoop $flatten();
}

# TaintIn, order R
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

# TaintReach, order A
struct TaintReach {
  k @0 :UInt32;
  x @1 :TaintReachMid $flatten();
}

struct TaintReachMid {
  k @0 :UInt32;
  c @1 :TaintReachA $flatten();
}

struct TaintReachA {
  b @0 :TaintReachB $flatten();
}

struct TaintReachB {
  a @0 :TaintReachA $flatten();
}

# TaintReach, order R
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

# UseFlat, order A
struct UseFlat {
  h @0 :UseFlatHold(UseFlatDup);
}

struct UseFlatHold(T) {
  body @0 :T $flatten();
}

struct UseFlatDup {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

# UseFlat, order R
struct UseFlatDupR {
  a @0 :UInt32 $name("");
  b @1 :UInt32 $name("");
}

struct UseFlatHoldR(T) {
  body @0 :T $flatten();
}

struct UseFlatR {
  h @0 :UseFlatHoldR(UseFlatDupR);
}

# ShareKid, order A
struct ShareOne {
  k @0 :UInt32;
  kid @1 :ShareKid $flatten();
}

struct ShareTwo {
  k @0 :UInt32;
  kid @1 :ShareKid $flatten();
}

struct ShareKid {
  k @0 :UInt32;
}

# ShareKid, order R
struct ShareKidR {
  k @0 :UInt32;
}

struct ShareTwoR {
  k @0 :UInt32;
  kid @1 :ShareKidR $flatten();
}

struct ShareOneR {
  k @0 :UInt32;
  kid @1 :ShareKidR $flatten();
}
