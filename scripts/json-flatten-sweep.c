/* Schema sweep for the JSON encoder.
 * One row is a struct, a variant, and a flag of 0 or 1.
 * Link the test schema objects and the library, then run with no arguments.
 * cc -O2 -I lib -I <build> scripts/json-flatten-sweep.c <build>/libcapnp_c.so
 *    <build>/jsonann.capnp.c.o <build>/note.capnp.c.o
 *    <build>/reflect-other.capnp.c.o <build>/reflect.capnp.c.o -lm
 */
#include "capn-dyn.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

extern const struct capn_dyn_struct FlattenOptions_dyn;
extern const struct capn_dyn_struct DefaultNest_dyn;
extern const struct capn_dyn_struct DiscriminatorOptions_dyn;
extern const struct capn_dyn_struct Doc_dyn;
extern const struct capn_dyn_struct Pay_dyn;
extern const struct capn_dyn_struct ArmBox_dyn;
extern const struct capn_dyn_struct InnerU_dyn;
extern const struct capn_dyn_struct BoxU_dyn;
extern const struct capn_dyn_struct Node_dyn;
extern const struct capn_dyn_struct TwoEmpty_dyn;
extern const struct capn_dyn_struct TwoK_dyn;
extern const struct capn_dyn_struct ValK_dyn;
extern const struct capn_dyn_struct BothEmpty_dyn;
extern const struct capn_dyn_struct NamedVal_dyn;
extern const struct capn_dyn_struct MemberKey_dyn;
extern const struct capn_dyn_struct BothEmptyHueBox_dyn;
extern const struct capn_dyn_struct FlatBoth_dyn;
extern const struct capn_dyn_struct RecEmpty_dyn;
extern const struct capn_dyn_struct CycleB_dyn;
extern const struct capn_dyn_struct CycleA_dyn;
extern const struct capn_dyn_struct Wide0_dyn;
extern const struct capn_dyn_struct Wide1_dyn;
extern const struct capn_dyn_struct Wide2_dyn;
extern const struct capn_dyn_struct Wide3_dyn;
extern const struct capn_dyn_struct Wide4_dyn;
extern const struct capn_dyn_struct Wide5_dyn;
extern const struct capn_dyn_struct Wide6_dyn;
extern const struct capn_dyn_struct Wide7_dyn;
extern const struct capn_dyn_struct Wide8_dyn;
extern const struct capn_dyn_struct Wide9_dyn;
extern const struct capn_dyn_struct Wide10_dyn;
extern const struct capn_dyn_struct Wide11_dyn;
extern const struct capn_dyn_struct Wide12_dyn;
extern const struct capn_dyn_struct Wide13_dyn;
extern const struct capn_dyn_struct Wide14_dyn;
extern const struct capn_dyn_struct Wide15_dyn;
extern const struct capn_dyn_struct Wide16_dyn;
extern const struct capn_dyn_struct Wide17_dyn;
extern const struct capn_dyn_struct Wide18_dyn;
extern const struct capn_dyn_struct Wide19_dyn;
extern const struct capn_dyn_struct Wide20_dyn;
extern const struct capn_dyn_struct Wide21_dyn;
extern const struct capn_dyn_struct Wide22_dyn;
extern const struct capn_dyn_struct Wide23_dyn;
extern const struct capn_dyn_struct Wide24_dyn;
extern const struct capn_dyn_struct Wide25_dyn;
extern const struct capn_dyn_struct Wide26_dyn;
extern const struct capn_dyn_struct Wide27_dyn;
extern const struct capn_dyn_struct Wide28_dyn;
extern const struct capn_dyn_struct Wide29_dyn;
extern const struct capn_dyn_struct Wide30_dyn;
extern const struct capn_dyn_struct Wide31_dyn;
extern const struct capn_dyn_struct Wide32_dyn;
extern const struct capn_dyn_struct Wide33_dyn;
extern const struct capn_dyn_struct Wide34_dyn;
extern const struct capn_dyn_struct Wide35_dyn;
extern const struct capn_dyn_struct Wide36_dyn;
extern const struct capn_dyn_struct Wide37_dyn;
extern const struct capn_dyn_struct Wide38_dyn;
extern const struct capn_dyn_struct Wide39_dyn;
extern const struct capn_dyn_struct Wide40_dyn;
extern const struct capn_dyn_struct Wide41_dyn;
extern const struct capn_dyn_struct Wide42_dyn;
extern const struct capn_dyn_struct Wide43_dyn;
extern const struct capn_dyn_struct Wide44_dyn;
extern const struct capn_dyn_struct Wide45_dyn;
extern const struct capn_dyn_struct Wide46_dyn;
extern const struct capn_dyn_struct Wide47_dyn;
extern const struct capn_dyn_struct Wide48_dyn;
extern const struct capn_dyn_struct Wide49_dyn;
extern const struct capn_dyn_struct Wide50_dyn;
extern const struct capn_dyn_struct Wide51_dyn;
extern const struct capn_dyn_struct Wide52_dyn;
extern const struct capn_dyn_struct Wide53_dyn;
extern const struct capn_dyn_struct Wide54_dyn;
extern const struct capn_dyn_struct Wide55_dyn;
extern const struct capn_dyn_struct Wide56_dyn;
extern const struct capn_dyn_struct Wide57_dyn;
extern const struct capn_dyn_struct Wide58_dyn;
extern const struct capn_dyn_struct Wide59_dyn;
extern const struct capn_dyn_struct Wide60_dyn;
extern const struct capn_dyn_struct Wide61_dyn;
extern const struct capn_dyn_struct Wide62_dyn;
extern const struct capn_dyn_struct Wide63_dyn;
extern const struct capn_dyn_struct WideBad_dyn;
extern const struct capn_dyn_struct WideRoot_dyn;
extern const struct capn_dyn_struct KeyPair_dyn;
extern const struct capn_dyn_struct KeyPairList_dyn;
extern const struct capn_dyn_struct HueList_dyn;
extern const struct capn_dyn_struct OtherPair_dyn;
extern const struct capn_dyn_struct HoldsOther_dyn;
extern const struct capn_dyn_struct HoldsOtherList_dyn;
extern const struct capn_dyn_struct SelfList_dyn;
extern const struct capn_dyn_struct Dup_dyn;
extern const struct capn_dyn_struct DupText_dyn;
extern const struct capn_dyn_struct GEmpty_dyn;
extern const struct capn_dyn_struct NamedBoth_dyn;
extern const struct capn_dyn_struct GClash_dyn;
extern const struct capn_dyn_struct FlatWrap_dyn;
extern const struct capn_dyn_struct AbsentDup_dyn;
extern const struct capn_dyn_struct AbsentArm_dyn;
extern const struct capn_dyn_struct OneEmpty_dyn;
extern const struct capn_dyn_struct DiscEmpty_dyn;
extern const struct capn_dyn_struct OneHue_dyn;
extern const struct capn_dyn_struct HueField_dyn;
extern const struct capn_dyn_struct HueFieldList_dyn;
extern const struct capn_dyn_struct HueGroup_dyn;
extern const struct capn_dyn_struct HueFlat_dyn;
extern const struct capn_dyn_struct PrefixNames_dyn;
extern const struct capn_dyn_struct CycleDup_dyn;
extern const struct capn_dyn_struct CycleDupList_dyn;
extern const struct capn_dyn_struct ManyNames_dyn;
extern const struct capn_dyn_struct ManyDup_dyn;
extern const struct capn_dyn_struct ParamBox_dyn;
extern const struct capn_dyn_struct Top_dyn;
extern const struct capn_dyn_struct TopRev_dyn;
extern const struct capn_dyn_struct AboveLate_dyn;
extern const struct capn_dyn_struct DupLate_dyn;
extern const struct capn_dyn_struct OtherLate_dyn;
extern const struct capn_dyn_struct OtherEarly_dyn;
extern const struct capn_dyn_struct DupEarly_dyn;
extern const struct capn_dyn_struct AboveEarly_dyn;
extern const struct capn_dyn_struct AcycDup_dyn;
extern const struct capn_dyn_struct EarlyBit_dyn;
extern const struct capn_dyn_struct EarlyWrap_dyn;
extern const struct capn_dyn_struct LateBit_dyn;
extern const struct capn_dyn_struct LateWrap_dyn;
extern const struct capn_dyn_struct GroupClash_dyn;
extern const struct capn_dyn_struct GroupClashR_dyn;
extern const struct capn_dyn_struct SameParent_dyn;
extern const struct capn_dyn_struct SameChild_dyn;
extern const struct capn_dyn_struct SameChildR_dyn;
extern const struct capn_dyn_struct SameParentR_dyn;
extern const struct capn_dyn_struct Sib_dyn;
extern const struct capn_dyn_struct SibR_dyn;
extern const struct capn_dyn_struct TwoA_dyn;
extern const struct capn_dyn_struct TwoAx_dyn;
extern const struct capn_dyn_struct TwoAy_dyn;
extern const struct capn_dyn_struct TwoAyR_dyn;
extern const struct capn_dyn_struct TwoAxR_dyn;
extern const struct capn_dyn_struct TwoAR_dyn;
extern const struct capn_dyn_struct PrefBad_dyn;
extern const struct capn_dyn_struct PrefBadKid_dyn;
extern const struct capn_dyn_struct PrefBadKidR_dyn;
extern const struct capn_dyn_struct PrefBadR_dyn;
extern const struct capn_dyn_struct PBad_dyn;
extern const struct capn_dyn_struct PBadKid_dyn;
extern const struct capn_dyn_struct PBadKidR_dyn;
extern const struct capn_dyn_struct PBadR_dyn;
extern const struct capn_dyn_struct Dia1_dyn;
extern const struct capn_dyn_struct Dia0_dyn;
extern const struct capn_dyn_struct Dia0R_dyn;
extern const struct capn_dyn_struct Dia1R_dyn;
extern const struct capn_dyn_struct FlatTag_dyn;
extern const struct capn_dyn_struct FlatTagR_dyn;
extern const struct capn_dyn_struct Nest_dyn;
extern const struct capn_dyn_struct NestMid_dyn;
extern const struct capn_dyn_struct NestLeaf_dyn;
extern const struct capn_dyn_struct NestLeafR_dyn;
extern const struct capn_dyn_struct NestMidR_dyn;
extern const struct capn_dyn_struct NestR_dyn;
extern const struct capn_dyn_struct CrossEmpty_dyn;
extern const struct capn_dyn_struct CrossKid_dyn;
extern const struct capn_dyn_struct CrossKidR_dyn;
extern const struct capn_dyn_struct CrossEmptyR_dyn;
extern const struct capn_dyn_struct SibEmpty_dyn;
extern const struct capn_dyn_struct SibEmptyX_dyn;
extern const struct capn_dyn_struct SibEmptyY_dyn;
extern const struct capn_dyn_struct SibEmptyYR_dyn;
extern const struct capn_dyn_struct SibEmptyXR_dyn;
extern const struct capn_dyn_struct SibEmptyR_dyn;
extern const struct capn_dyn_struct PreEmpty_dyn;
extern const struct capn_dyn_struct PreEmptyKid_dyn;
extern const struct capn_dyn_struct PreEmptyKidR_dyn;
extern const struct capn_dyn_struct PreEmptyR_dyn;
extern const struct capn_dyn_struct FlatBothU_dyn;
extern const struct capn_dyn_struct FlatBothUKid_dyn;
extern const struct capn_dyn_struct FlatBothUKidR_dyn;
extern const struct capn_dyn_struct FlatBothUR_dyn;
extern const struct capn_dyn_struct UFlatBad_dyn;
extern const struct capn_dyn_struct UFlatBadKid_dyn;
extern const struct capn_dyn_struct UFlatBadKidR_dyn;
extern const struct capn_dyn_struct UFlatBadR_dyn;
extern const struct capn_dyn_struct OkParent_dyn;
extern const struct capn_dyn_struct OkKid_dyn;
extern const struct capn_dyn_struct OkKidR_dyn;
extern const struct capn_dyn_struct OkParentR_dyn;
extern const struct capn_dyn_struct PrefOk_dyn;
extern const struct capn_dyn_struct PrefOkKid_dyn;
extern const struct capn_dyn_struct PrefOkKidR_dyn;
extern const struct capn_dyn_struct PrefOkR_dyn;
extern const struct capn_dyn_struct POk_dyn;
extern const struct capn_dyn_struct POkKid_dyn;
extern const struct capn_dyn_struct POkKidR_dyn;
extern const struct capn_dyn_struct POkR_dyn;
extern const struct capn_dyn_struct UniqueParent_dyn;
extern const struct capn_dyn_struct UniqueKid_dyn;
extern const struct capn_dyn_struct UniqueKidR_dyn;
extern const struct capn_dyn_struct UniqueParentR_dyn;
extern const struct capn_dyn_struct OnlyEmpty_dyn;
extern const struct capn_dyn_struct OnlyEmptyR_dyn;
extern const struct capn_dyn_struct NestOk_dyn;
extern const struct capn_dyn_struct NestOkR_dyn;
extern const struct capn_dyn_struct DiscEmptyC_dyn;
extern const struct capn_dyn_struct DiscEmptyCR_dyn;
extern const struct capn_dyn_struct FlatCtl_dyn;
extern const struct capn_dyn_struct FlatCtlKid_dyn;
extern const struct capn_dyn_struct FlatCtlKidR_dyn;
extern const struct capn_dyn_struct FlatCtlR_dyn;
extern const struct capn_dyn_struct OneEmptyC_dyn;
extern const struct capn_dyn_struct OneEmptyCR_dyn;
extern const struct capn_dyn_struct UFlatOk_dyn;
extern const struct capn_dyn_struct UFlatOkX_dyn;
extern const struct capn_dyn_struct UFlatOkY_dyn;
extern const struct capn_dyn_struct UFlatOkYR_dyn;
extern const struct capn_dyn_struct UFlatOkXR_dyn;
extern const struct capn_dyn_struct UFlatOkR_dyn;
extern const struct capn_dyn_struct Rev2A_dyn;
extern const struct capn_dyn_struct Rev2Dup_dyn;
extern const struct capn_dyn_struct Rev2Cycle_dyn;
extern const struct capn_dyn_struct Rev2Parent_dyn;
extern const struct capn_dyn_struct Rev2ParentR_dyn;
extern const struct capn_dyn_struct Rev2CycleR_dyn;
extern const struct capn_dyn_struct Rev2DupR_dyn;
extern const struct capn_dyn_struct Rev2AR_dyn;
extern const struct capn_dyn_struct Rev7A_dyn;
extern const struct capn_dyn_struct Rev7B_dyn;
extern const struct capn_dyn_struct Rev7C_dyn;
extern const struct capn_dyn_struct Rev7Dup_dyn;
extern const struct capn_dyn_struct Rev7DupR_dyn;
extern const struct capn_dyn_struct Rev7CR_dyn;
extern const struct capn_dyn_struct Rev7BR_dyn;
extern const struct capn_dyn_struct Rev7AR_dyn;
extern const struct capn_dyn_struct TaintIn_dyn;
extern const struct capn_dyn_struct TaintInLoop_dyn;
extern const struct capn_dyn_struct TaintInBack_dyn;
extern const struct capn_dyn_struct TaintInBackR_dyn;
extern const struct capn_dyn_struct TaintInLoopR_dyn;
extern const struct capn_dyn_struct TaintInR_dyn;
extern const struct capn_dyn_struct TaintReach_dyn;
extern const struct capn_dyn_struct TaintReachMid_dyn;
extern const struct capn_dyn_struct TaintReachA_dyn;
extern const struct capn_dyn_struct TaintReachB_dyn;
extern const struct capn_dyn_struct TaintReachBR_dyn;
extern const struct capn_dyn_struct TaintReachAR_dyn;
extern const struct capn_dyn_struct TaintReachMidR_dyn;
extern const struct capn_dyn_struct TaintReachR_dyn;
extern const struct capn_dyn_struct UseFlat_dyn;
extern const struct capn_dyn_struct UseFlatHold_dyn;
extern const struct capn_dyn_struct UseFlatDup_dyn;
extern const struct capn_dyn_struct UseFlatDupR_dyn;
extern const struct capn_dyn_struct UseFlatHoldR_dyn;
extern const struct capn_dyn_struct UseFlatR_dyn;
extern const struct capn_dyn_struct ShareOne_dyn;
extern const struct capn_dyn_struct ShareTwo_dyn;
extern const struct capn_dyn_struct ShareKid_dyn;
extern const struct capn_dyn_struct ShareKidR_dyn;
extern const struct capn_dyn_struct ShareTwoR_dyn;
extern const struct capn_dyn_struct ShareOneR_dyn;
extern const struct capn_dyn_struct Note_dyn;
extern const struct capn_dyn_struct Defaults_dyn;
extern const struct capn_dyn_struct Unions_dyn;
extern const struct capn_dyn_struct Lists_dyn;
extern const struct capn_dyn_struct Any_dyn;
extern const struct capn_dyn_struct Box_dyn;
extern const struct capn_dyn_struct Pair_dyn;
extern const struct capn_dyn_struct Holder_dyn;
extern const struct capn_dyn_struct Holder_Inner_dyn;
extern const struct capn_dyn_struct UsesInherit_dyn;
extern const struct capn_dyn_struct BrandLeaf_dyn;
extern const struct capn_dyn_struct Trio_dyn;
extern const struct capn_dyn_struct UsesBrandLists_dyn;
extern const struct capn_dyn_struct Grouped_dyn;
extern const struct capn_dyn_struct UsesGrouped_dyn;
extern const struct capn_dyn_struct UsesGenerics_dyn;
extern const struct capn_dyn_struct Nested_dyn;
extern const struct capn_dyn_struct Nested_Inner_dyn;
extern const struct capn_dyn_struct Nested_Inner_Deep_dyn;
extern const struct capn_dyn_struct Calc_Params_dyn;
extern const struct capn_dyn_struct HasCap_dyn;
extern const struct capn_dyn_struct Flagged_dyn;
extern const struct capn_dyn_struct Big_dyn;
extern const struct capn_dyn_struct Ordered_dyn;
extern const struct capn_dyn_struct FirstIsPointer_dyn;
extern const struct capn_dyn_struct PT_dyn;
extern const struct capn_dyn_struct LT_dyn;
extern const struct capn_dyn_struct LST_dyn;
extern const struct capn_dyn_struct Other_dyn;
static const struct capn_dyn_struct *shapes[] = {
&FlattenOptions_dyn,
&DefaultNest_dyn,
&DiscriminatorOptions_dyn,
&Doc_dyn,
&Pay_dyn,
&ArmBox_dyn,
&InnerU_dyn,
&BoxU_dyn,
&Node_dyn,
&TwoEmpty_dyn,
&TwoK_dyn,
&ValK_dyn,
&BothEmpty_dyn,
&NamedVal_dyn,
&MemberKey_dyn,
&BothEmptyHueBox_dyn,
&FlatBoth_dyn,
&RecEmpty_dyn,
&CycleB_dyn,
&CycleA_dyn,
&Wide0_dyn,
&Wide1_dyn,
&Wide2_dyn,
&Wide3_dyn,
&Wide4_dyn,
&Wide5_dyn,
&Wide6_dyn,
&Wide7_dyn,
&Wide8_dyn,
&Wide9_dyn,
&Wide10_dyn,
&Wide11_dyn,
&Wide12_dyn,
&Wide13_dyn,
&Wide14_dyn,
&Wide15_dyn,
&Wide16_dyn,
&Wide17_dyn,
&Wide18_dyn,
&Wide19_dyn,
&Wide20_dyn,
&Wide21_dyn,
&Wide22_dyn,
&Wide23_dyn,
&Wide24_dyn,
&Wide25_dyn,
&Wide26_dyn,
&Wide27_dyn,
&Wide28_dyn,
&Wide29_dyn,
&Wide30_dyn,
&Wide31_dyn,
&Wide32_dyn,
&Wide33_dyn,
&Wide34_dyn,
&Wide35_dyn,
&Wide36_dyn,
&Wide37_dyn,
&Wide38_dyn,
&Wide39_dyn,
&Wide40_dyn,
&Wide41_dyn,
&Wide42_dyn,
&Wide43_dyn,
&Wide44_dyn,
&Wide45_dyn,
&Wide46_dyn,
&Wide47_dyn,
&Wide48_dyn,
&Wide49_dyn,
&Wide50_dyn,
&Wide51_dyn,
&Wide52_dyn,
&Wide53_dyn,
&Wide54_dyn,
&Wide55_dyn,
&Wide56_dyn,
&Wide57_dyn,
&Wide58_dyn,
&Wide59_dyn,
&Wide60_dyn,
&Wide61_dyn,
&Wide62_dyn,
&Wide63_dyn,
&WideBad_dyn,
&WideRoot_dyn,
&KeyPair_dyn,
&KeyPairList_dyn,
&HueList_dyn,
&OtherPair_dyn,
&HoldsOther_dyn,
&HoldsOtherList_dyn,
&SelfList_dyn,
&Dup_dyn,
&DupText_dyn,
&GEmpty_dyn,
&NamedBoth_dyn,
&GClash_dyn,
&FlatWrap_dyn,
&AbsentDup_dyn,
&AbsentArm_dyn,
&OneEmpty_dyn,
&DiscEmpty_dyn,
&OneHue_dyn,
&HueField_dyn,
&HueFieldList_dyn,
&HueGroup_dyn,
&HueFlat_dyn,
&PrefixNames_dyn,
&CycleDup_dyn,
&CycleDupList_dyn,
&ManyNames_dyn,
&ManyDup_dyn,
&ParamBox_dyn,
&Top_dyn,
&TopRev_dyn,
&AboveLate_dyn,
&DupLate_dyn,
&OtherLate_dyn,
&OtherEarly_dyn,
&DupEarly_dyn,
&AboveEarly_dyn,
&AcycDup_dyn,
&EarlyBit_dyn,
&EarlyWrap_dyn,
&LateBit_dyn,
&LateWrap_dyn,
&GroupClash_dyn,
&GroupClashR_dyn,
&SameParent_dyn,
&SameChild_dyn,
&SameChildR_dyn,
&SameParentR_dyn,
&Sib_dyn,
&SibR_dyn,
&TwoA_dyn,
&TwoAx_dyn,
&TwoAy_dyn,
&TwoAyR_dyn,
&TwoAxR_dyn,
&TwoAR_dyn,
&PrefBad_dyn,
&PrefBadKid_dyn,
&PrefBadKidR_dyn,
&PrefBadR_dyn,
&PBad_dyn,
&PBadKid_dyn,
&PBadKidR_dyn,
&PBadR_dyn,
&Dia1_dyn,
&Dia0_dyn,
&Dia0R_dyn,
&Dia1R_dyn,
&FlatTag_dyn,
&FlatTagR_dyn,
&Nest_dyn,
&NestMid_dyn,
&NestLeaf_dyn,
&NestLeafR_dyn,
&NestMidR_dyn,
&NestR_dyn,
&CrossEmpty_dyn,
&CrossKid_dyn,
&CrossKidR_dyn,
&CrossEmptyR_dyn,
&SibEmpty_dyn,
&SibEmptyX_dyn,
&SibEmptyY_dyn,
&SibEmptyYR_dyn,
&SibEmptyXR_dyn,
&SibEmptyR_dyn,
&PreEmpty_dyn,
&PreEmptyKid_dyn,
&PreEmptyKidR_dyn,
&PreEmptyR_dyn,
&FlatBothU_dyn,
&FlatBothUKid_dyn,
&FlatBothUKidR_dyn,
&FlatBothUR_dyn,
&UFlatBad_dyn,
&UFlatBadKid_dyn,
&UFlatBadKidR_dyn,
&UFlatBadR_dyn,
&OkParent_dyn,
&OkKid_dyn,
&OkKidR_dyn,
&OkParentR_dyn,
&PrefOk_dyn,
&PrefOkKid_dyn,
&PrefOkKidR_dyn,
&PrefOkR_dyn,
&POk_dyn,
&POkKid_dyn,
&POkKidR_dyn,
&POkR_dyn,
&UniqueParent_dyn,
&UniqueKid_dyn,
&UniqueKidR_dyn,
&UniqueParentR_dyn,
&OnlyEmpty_dyn,
&OnlyEmptyR_dyn,
&NestOk_dyn,
&NestOkR_dyn,
&DiscEmptyC_dyn,
&DiscEmptyCR_dyn,
&FlatCtl_dyn,
&FlatCtlKid_dyn,
&FlatCtlKidR_dyn,
&FlatCtlR_dyn,
&OneEmptyC_dyn,
&OneEmptyCR_dyn,
&UFlatOk_dyn,
&UFlatOkX_dyn,
&UFlatOkY_dyn,
&UFlatOkYR_dyn,
&UFlatOkXR_dyn,
&UFlatOkR_dyn,
&Rev2A_dyn,
&Rev2Dup_dyn,
&Rev2Cycle_dyn,
&Rev2Parent_dyn,
&Rev2ParentR_dyn,
&Rev2CycleR_dyn,
&Rev2DupR_dyn,
&Rev2AR_dyn,
&Rev7A_dyn,
&Rev7B_dyn,
&Rev7C_dyn,
&Rev7Dup_dyn,
&Rev7DupR_dyn,
&Rev7CR_dyn,
&Rev7BR_dyn,
&Rev7AR_dyn,
&TaintIn_dyn,
&TaintInLoop_dyn,
&TaintInBack_dyn,
&TaintInBackR_dyn,
&TaintInLoopR_dyn,
&TaintInR_dyn,
&TaintReach_dyn,
&TaintReachMid_dyn,
&TaintReachA_dyn,
&TaintReachB_dyn,
&TaintReachBR_dyn,
&TaintReachAR_dyn,
&TaintReachMidR_dyn,
&TaintReachR_dyn,
&UseFlat_dyn,
&UseFlatHold_dyn,
&UseFlatDup_dyn,
&UseFlatDupR_dyn,
&UseFlatHoldR_dyn,
&UseFlatR_dyn,
&ShareOne_dyn,
&ShareTwo_dyn,
&ShareKid_dyn,
&ShareKidR_dyn,
&ShareTwoR_dyn,
&ShareOneR_dyn,
&Note_dyn,
&Defaults_dyn,
&Unions_dyn,
&Lists_dyn,
&Any_dyn,
&Box_dyn,
&Pair_dyn,
&Holder_dyn,
&Holder_Inner_dyn,
&UsesInherit_dyn,
&BrandLeaf_dyn,
&Trio_dyn,
&UsesBrandLists_dyn,
&Grouped_dyn,
&UsesGrouped_dyn,
&UsesGenerics_dyn,
&Nested_dyn,
&Nested_Inner_dyn,
&Nested_Inner_Deep_dyn,
&Calc_Params_dyn,
&HasCap_dyn,
&Flagged_dyn,
&Big_dyn,
&Ordered_dyn,
&FirstIsPointer_dyn,
&PT_dyn,
&LT_dyn,
&LST_dyn,
&Other_dyn,
};

static const int nshapes = (int)(sizeof shapes / sizeof shapes[0]);

static uint32_t fnv1a(const char *s)
{
	uint32_t h = 2166136261u;
	if (s == NULL)
		return 0;
	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 16777619u;
	}
	return h;
}

static int pointer_kind(int k)
{
	return k == CAPN_DYN_TEXT || k == CAPN_DYN_DATA || k == CAPN_DYN_LIST ||
	       k == CAPN_DYN_STRUCT || k == CAPN_DYN_ANYPOINTER;
}

static capn_ptr alloc_shape(struct capn *c, const struct capn_dyn_struct *s)
{
	capn_ptr p = {CAPN_NULL};
	if (s->data_words > 2048 || s->pointers > 2048)
		return p;
	p = capn_new_struct(capn_root(c).seg, (int)s->data_words * 8, s->pointers);
	return p;
}

static capn_ptr one_list(struct capn_segment *seg, const struct capn_dyn_type *elem)
{
	capn_ptr none = {CAPN_NULL};
	if (elem == NULL)
		return capn_new_ptr_list(seg, 1);
	switch (elem->kind) {
	case CAPN_DYN_VOID:
		return capn_new_list(seg, 1, 0, 0);
	case CAPN_DYN_BOOL:
		return capn_new_list1(seg, 1).p;
	case CAPN_DYN_INT8:
	case CAPN_DYN_UINT8:
		return capn_new_list8(seg, 1).p;
	case CAPN_DYN_INT16:
	case CAPN_DYN_UINT16:
		return capn_new_list16(seg, 1).p;
	case CAPN_DYN_INT32:
	case CAPN_DYN_UINT32:
	case CAPN_DYN_FLOAT32:
	case CAPN_DYN_ENUM:
		return capn_new_list32(seg, 1).p;
	case CAPN_DYN_INT64:
	case CAPN_DYN_UINT64:
	case CAPN_DYN_FLOAT64:
		return capn_new_list64(seg, 1).p;
	case CAPN_DYN_STRUCT:
		if (elem->st == NULL || elem->st->data_words > 2048 || elem->st->pointers > 2048)
			return none;
		return capn_new_struct_list(seg, 1, (int)elem->st->data_words * 8,
		                            elem->st->pointers);
	default:
		return capn_new_ptr_list(seg, 1);
	}
}

static void fill_field(struct capn *c, capn_ptr root, const struct capn_dyn_struct *s,
                       const struct capn_dyn_field *f)
{
	capn_text tx;
	capn_list8 b;
	capn_data d;
	capn_ptr child;

	if (f->discriminant != CAPN_DYN_NO_DISCRIMINANT)
		capn_dyn_set_which(s, root, f);
	if (f->is_group)
		return;
	switch (f->type.kind) {
	case CAPN_DYN_TEXT:
		tx.str = "hi";
		tx.len = 2;
		tx.seg = NULL;
		capn_set_text(root, (int)f->offset, tx);
		break;
	case CAPN_DYN_DATA:
		b = capn_new_list8(root.seg, 1);
		capn_set8(b, 0, 0x61);
		d.p = b.p;
		capn_set_data(root, (int)f->offset, d);
		break;
	case CAPN_DYN_LIST:
		child = one_list(root.seg, f->type.elem);
		if (child.type != CAPN_NULL)
			capn_setp(root, (int)f->offset, child);
		break;
	case CAPN_DYN_STRUCT:
		if (f->type.st == NULL || f->type.st->data_words > 2048 ||
		    f->type.st->pointers > 2048)
			break;
		child = capn_new_struct(root.seg, (int)f->type.st->data_words * 8,
		                        f->type.st->pointers);
		capn_setp(root, (int)f->offset, child);
		break;
	case CAPN_DYN_ANYPOINTER:
		child = capn_new_struct(root.seg, 8, 0);
		capn_setp(root, (int)f->offset, child);
		break;
	default:
		break;
	}
}

static void emit_case(const struct capn_dyn_struct *s, const char *variant, int flags,
                      capn_ptr root)
{
	char *out;
	uint32_t h;
	int n;
	struct capn *c = root.seg ? root.seg->capn : NULL;

	if (c != NULL) {
		c->decode_err = 0;
		c->traversal_used = 0;
	}
	out = capn_dyn_to_json(s, root, flags);
	h = fnv1a(out);
	n = out ? (int)strlen(out) : -1;
	printf("%s\t%s\t%d\t%d\t%zu\t%u\t%d\t", s->name, variant, flags,
	       c ? c->decode_err : -1, c ? c->traversal_used : 0, h, n);
	if (out == NULL)
		fputs("(none)", stdout);
	else if (n > 180) {
		fwrite(out, 1, 180, stdout);
		fputs("...", stdout);
	} else
		fputs(out, stdout);
	fputc('\n', stdout);
	free(out);
}

static void run_shape(const struct capn_dyn_struct *s)
{
	struct capn c;
	capn_ptr root;
	int i, flags;

	capn_init_malloc(&c);
	root = alloc_shape(&c, s);
	if (root.type == CAPN_NULL && (s->data_words != 0 || s->pointers != 0)) {
		printf("%s\tzero\t0\t-1\t0\t0\t-1\tALLOC\n", s->name);
		capn_free(&c);
		return;
	}
	for (flags = 0; flags < 2; flags++)
		emit_case(s, "zero", flags, root);
	capn_free(&c);

	for (i = 0; i < s->nfields; i++) {
		const struct capn_dyn_field *f = &s->fields[i];
		char variant[64];

		if (f->is_group || !pointer_kind(f->type.kind))
			continue;
		snprintf(variant, sizeof variant, "set%d", i);
		capn_init_malloc(&c);
		root = alloc_shape(&c, s);
		if (root.type == CAPN_NULL && (s->data_words != 0 || s->pointers != 0)) {
			capn_free(&c);
			continue;
		}
		fill_field(&c, root, s, f);
		for (flags = 0; flags < 2; flags++)
			emit_case(s, variant, flags, root);
		capn_free(&c);
	}
}

int main(int argc, char **argv)
{
	int i, only = -1;
	struct rlimit rl;

	if (argc > 1)
		only = atoi(argv[1]);
	rl.rlim_cur = 8 * 1024 * 1024;
	rl.rlim_max = 8 * 1024 * 1024;
	setrlimit(RLIMIT_STACK, &rl);
	alarm(8);
	if (only >= 0 && only < nshapes)
		run_shape(shapes[only]);
	else {
		for (i = 0; i < nshapes; i++)
			run_shape(shapes[i]);
	}
	return 0;
}
