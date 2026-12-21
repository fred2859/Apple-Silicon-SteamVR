#pragma once
#include <cstdint>
namespace mvr_display_preflight {
constexpr uint32_t indexDisplayVendor=0x5996,indexDisplayProduct=0x91a8;
inline bool exactIndexDisplay(uint32_t vendor,uint32_t product,bool builtIn){
 return !builtIn&&vendor==indexDisplayVendor&&product==indexDisplayProduct;
}
enum class Result { QueryFailed,NoHeadsetUsb,AmbiguousUsb,AmbiguousDisplay,NoDisplayPortLink,DisplayNotExposed,TargetNotUsable,PublicTargetCandidate };
struct Observation {
 bool queryOK=false;
 unsigned indexUsb=0,matchingDisplays=0,usableDisplays=0;
 unsigned dpPorts=0,dpExplicitNoLink=0;
};
inline Result classify(const Observation& v) {
 if(!v.queryOK)return Result::QueryFailed;
 if(!v.indexUsb)return Result::NoHeadsetUsb;
 if(v.indexUsb!=1)return Result::AmbiguousUsb;
 if(v.matchingDisplays>1)return Result::AmbiguousDisplay;
 if(!v.matchingDisplays) {
  if(v.dpPorts&&v.dpExplicitNoLink==v.dpPorts)return Result::NoDisplayPortLink;
  return Result::DisplayNotExposed;
 }
 if(v.usableDisplays!=1)return Result::TargetNotUsable;
 return Result::PublicTargetCandidate;
}
inline const char* name(Result r) {
 switch(r){
 case Result::QueryFailed:return "query_failed";
 case Result::NoHeadsetUsb:return "no_index_usb";
 case Result::AmbiguousUsb:return "ambiguous_index_usb";
 case Result::AmbiguousDisplay:return "ambiguous_index_display";
 case Result::NoDisplayPortLink:return "no_displayport_link_observed";
 case Result::DisplayNotExposed:return "index_display_not_exposed";
 case Result::TargetNotUsable:return "index_display_not_usable";
 case Result::PublicTargetCandidate:return "public_display_candidate_only";
 }
 return "query_failed";
}
}
