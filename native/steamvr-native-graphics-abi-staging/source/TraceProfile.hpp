#pragma once
#include <cstdlib>
#include <cstring>
#include <cstddef>
// Only the project-owned diagnostic launcher may request the extended trace
// profile. This does not change any live media, GPU or swapchain pool.
namespace mvrtrace {
constexpr std::size_t shortCapacity=3200,longCapacity=32000;
inline bool longProfile(){
 const char* flag=std::getenv("MVR_LOCAL_FIVE_MINUTE");
 const char* count=std::getenv("MVR_LIVE_FRAMES");
 const char* request=std::getenv("MVR_PRIVATE_TEST_FRAMES");
 const char* own=std::getenv("MVR_PRIVATE_OPENVR_SCENE");
 return flag&&!std::strcmp(flag,"1")&&count&&!std::strcmp(count,"27000")&&
   request&&!std::strcmp(request,"27000")&&own&&!std::strcmp(own,"1");
}
inline std::size_t capacity(){return longProfile()?longCapacity:shortCapacity;}
}
