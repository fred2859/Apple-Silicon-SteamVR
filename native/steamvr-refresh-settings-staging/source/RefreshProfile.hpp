#pragma once
#include <cstdlib>
#include <cstring>
namespace mvrprefs {
// Restricted to the authenticated, owned simulator settings diagnostic.
inline int rate(){
 const char* x=std::getenv("MVR_LOCAL_SETTINGS_REFRESH");
 if(!x)return 0;
 if(!strcmp(x,"80"))return 80;
 if(!strcmp(x,"90"))return 90;
 return -1;
}
inline bool permitted(float fps){
 int r=rate();
 if(r==0)return fps==90;
 auto mode=std::getenv("MVR_LOCAL_TYPED_STATUS");
 auto control=std::getenv("MVR_PRIVATE_OPENVR_SCENE");
 return r>0&&mode&&!strcmp(mode,"1")&&control&&!strcmp(control,"1")&&fps==r;
}
}
